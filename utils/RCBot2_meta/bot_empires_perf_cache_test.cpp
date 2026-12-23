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

void TestPropKeyOwnedStringEqualityAndCollisions()
{
	using namespace EmpiresPerf;

	const int dummyTableA = 1;
	const int dummyTableB = 2;

	PropKey ownedA;
	ownedA.tableOwner = &dummyTableA;
	ownedA.propName = nullptr;
	ownedA.ownedName = "m_iHealth";

	PropKey ownedB;
	ownedB.tableOwner = &dummyTableA;
	ownedB.propName = nullptr;
	ownedB.ownedName = "m_iMaxHealth";

	PropKey ownedACopy;
	ownedACopy.tableOwner = &dummyTableA;
	ownedACopy.propName = nullptr;
	ownedACopy.ownedName = "m_iHealth";

	PropKey ownedOtherTable;
	ownedOtherTable.tableOwner = &dummyTableB;
	ownedOtherTable.propName = nullptr;
	ownedOtherTable.ownedName = "m_iHealth";

	// Two distinct owned keys on the same table must NEVER compare equal (regression: nullptr == nullptr).
	Expect(!(ownedA == ownedB), "distinct owned PropKeys on same table are not equal");
	Expect(ownedA == ownedACopy, "identical owned PropKeys on same table are equal");
	Expect(!(ownedA == ownedOtherTable), "same owned prop name on different tables are not equal");

	// Borrowed lookup key matches stored owned key and respects pointer/content equality.
	PropKey lookupA;
	lookupA.tableOwner = &dummyTableA;
	lookupA.propName = "m_iHealth";
	Expect(lookupA == ownedA, "borrowed PropKey matches owned PropKey");
	Expect(!(lookupA == ownedB), "borrowed PropKey does not match different owned PropKey");

	char dynBuf[] = "m_iHealth";
	PropKey lookupADyn;
	lookupADyn.tableOwner = &dummyTableA;
	lookupADyn.propName = dynBuf;
	Expect(lookupA == lookupADyn, "distinct non-null pointers with identical string compare equal");

	// Force a guaranteed hash-bucket collision between two different owned keys in the same table.
	struct ConstantHash
	{
		std::size_t operator()(const PropKey&) const { return 42u; }
	};
	std::unordered_map<PropKey, int, ConstantHash> collidingMap;
	collidingMap.emplace(ownedA, 100);
	collidingMap.emplace(ownedB, 200);
	Expect(collidingMap.size() == 2, "colliding bucket retains both distinct owned PropKeys");

	PropKey lookupB;
	lookupB.tableOwner = &dummyTableA;
	lookupB.propName = "m_iMaxHealth";
	auto itA = collidingMap.find(lookupA);
	auto itB = collidingMap.find(lookupB);
	Expect(itA != collidingMap.end() && itA->second == 100, "lookup finds first owned key after collision");
	Expect(itB != collidingMap.end() && itB->second == 200, "lookup finds second owned key after collision");

	// Also exercise production PropKeyHash across many owned keys + rehashes on one table.
	std::unordered_map<PropKey, int, PropKeyHash> prodMap;
	for (int i = 0; i < 64; ++i)
	{
		PropKey store;
		store.tableOwner = &dummyTableA;
		store.propName = nullptr;
		store.ownedName = "m_prop_" + std::to_string(i);
		prodMap.emplace(std::move(store), i * 10);
	}
	Expect(prodMap.size() == 64, "production PropKeyHash map keeps all 64 owned keys across rehashes");
	for (int i = 0; i < 64; ++i)
	{
		const std::string name = "m_prop_" + std::to_string(i);
		PropKey q;
		q.tableOwner = &dummyTableA;
		q.propName = name.c_str();
		auto it = prodMap.find(q);
		Expect(it != prodMap.end() && it->second == i * 10, "production PropKeyHash lookup returns exact value");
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
	Expect(ClassifyEntityClass("func_clip_vphysics") == SnapshotCategory::VehicleClip, "func_clip_vphysics");
	Expect(ClassifyEntityClass("func_movelinear") == SnapshotCategory::MovableGate, "func_movelinear is MovableGate");
	Expect(ClassifyEntityClass("func_door") == SnapshotCategory::MovableGate, "func_door is MovableGate");
	Expect(ClassifyEntityClass("func_door_rotating") == SnapshotCategory::MovableGate, "func_door_rotating is MovableGate");
	Expect(ClassifyEntityClass("func_brush") == SnapshotCategory::MovableGate, "func_brush classified as MovableGate candidate");
	Expect(ClassifyEntityClass("emp_eng_map_brush") == SnapshotCategory::MapWall, "emp_eng_map_brush is MapWall");
	Expect(ClassifyEntityClass("env_sprite") == SnapshotCategory::None, "env_sprite ignored");
	Expect(ClassifyEntityClass(nullptr) == SnapshotCategory::None, "nullptr ignored");
	Expect(IsLockGateBrushName("be_east_gate_lock"), "gate lock brush matches");
	Expect(IsLockGateBrushName("DoorBlocker_1"), "case-insensitive door/block brush matches");
	Expect(!IsLockGateBrushName("bridge_abutment"), "ordinary func_brush is not a lock gate");
	Expect(!IsLockGateBrushName(nullptr), "nullptr targetname is not a lock gate");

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

void TestOccupiedEpochCacheEquivalenceAndLru()
{
	using namespace EmpiresPerf;

	struct SyntheticArea
	{
		unsigned id;
		float cx, cy, cz;
	};
	std::vector<SyntheticArea> areas;
	unsigned nextId = 1;
	for (int gx = 0; gx < 24; ++gx)
		for (int gy = 0; gy < 24; ++gy)
			areas.push_back({ nextId++, gx * 64.0f, gy * 64.0f, 0.0f });

	struct SynthBox
	{
		int entIndex;
		int serial;
		float mnX, mnY, mnZ;
		float mxX, mxY, mxZ;
		int solidFlags;
	};

	auto computeBoxEntry = [&](const SynthBox& b, const int tightHalf, const bool forVehicle) -> ObstacleAreaEntry {
		ObstacleAreaEntry e;
		const float nearMargin = static_cast<float>(tightHalf) + 64.0f;
		for (const SyntheticArea& a : areas)
		{
			const bool inNarrow = a.cx >= b.mnX - 16.0f && a.cx <= b.mxX + 16.0f &&
				a.cy >= b.mnY - 16.0f && a.cy <= b.mxY + 16.0f;
			const bool inWide = a.cx >= b.mnX - static_cast<float>(tightHalf) &&
				a.cx <= b.mxX + static_cast<float>(tightHalf) &&
				a.cy >= b.mnY - static_cast<float>(tightHalf) &&
				a.cy <= b.mxY + static_cast<float>(tightHalf);
			if (inNarrow)
				e.narrow.push_back({ a.id, a.cx, a.cy, a.cz });
			else if (inWide)
				e.wide.push_back({ a.id, a.cx, a.cy, a.cz });
			else if (forVehicle &&
				a.cx >= b.mnX - nearMargin && a.cx <= b.mxX + nearMargin &&
				a.cy >= b.mnY - nearMargin && a.cy <= b.mxY + nearMargin)
			{
				e.nearIds.push_back(a.id);
			}
		}
		return e;
	};

	// Boxes 0 and 1 are within 16 HU (merged into 1 connected group); box 2 sits across a narrow
	// gap (~140 HU) from box 1 so areas between them MUST trigger hotCost gap penalties.
	std::vector<SynthBox> world = {
		{ 301, 1, 200.0f, 200.0f, 0.0f, 300.0f, 300.0f, 96.0f, 0 },
		{ 302, 2, 310.0f, 200.0f, 0.0f, 410.0f, 300.0f, 96.0f, 0 }, // 10 HU from box 0 -> same group
		{ 303, 3, 550.0f, 200.0f, 0.0f, 650.0f, 300.0f, 96.0f, 0 }, // 140 HU from box 1 -> distinct group (gap!)
		{ 304, 4, 900.0f, 700.0f, 0.0f, 1020.0f, 820.0f, 96.0f, 0 },
	};

	IncrementalObstacleCache boxCache;
	OccupiedEpochCache epochCache;

	auto runAndCompare = [&](const int tightHalf, const bool forVehicle, const bool wantGaps,
		const unsigned startId, const unsigned goalId,
		const float fromX, const float fromY, const float toX, const float toY,
		const bool startBoxedIn, const float keepOutNearEnds, bool* outEpochHit)
	{
		// Build legacy ground truth directly (no epoch cache).
		std::set<unsigned> legacyOcc;
		std::set<unsigned> legacyGap;
		const float keepOutSq = keepOutNearEnds * keepOutNearEnds;
		std::vector<ObstacleAreaEntry> legEntries;
		legEntries.reserve(world.size());
		for (const SynthBox& b : world)
			legEntries.push_back(computeBoxEntry(b, tightHalf, forVehicle));
		for (const ObstacleAreaEntry& e : legEntries)
		{
			for (const CachedAreaHit& h : e.narrow)
				if (h.areaId != startId && h.areaId != goalId)
					legacyOcc.insert(h.areaId);
			for (const CachedAreaHit& h : e.wide)
			{
				if (h.areaId == startId || h.areaId == goalId)
					continue;
				const float dFrom = (h.cx - fromX) * (h.cx - fromX) + (h.cy - fromY) * (h.cy - fromY);
				const float dTo = (h.cx - toX) * (h.cx - toX) + (h.cy - toY) * (h.cy - toY);
				const bool nearEnd = (startBoxedIn && dFrom < keepOutSq) || (dTo < keepOutSq);
				if (!nearEnd)
					legacyOcc.insert(h.areaId);
			}
		}
		if (forVehicle && wantGaps && world.size() >= 2)
		{
			std::vector<int> grp(world.size());
			for (std::size_t a = 0; a < world.size(); ++a) grp[a] = static_cast<int>(a);
			for (std::size_t a = 0; a < world.size(); ++a)
				for (std::size_t b = a + 1; b < world.size(); ++b)
					if (world[a].mnX <= world[b].mxX + 16.0f && world[b].mnX <= world[a].mxX + 16.0f &&
						world[a].mnY <= world[b].mxY + 16.0f && world[b].mnY <= world[a].mxY + 16.0f)
					{
						const int fromG = grp[b], toG = grp[a];
						for (int& g : grp) if (g == fromG) g = toG;
					}
			std::unordered_map<unsigned, int> firstG;
			for (std::size_t a = 0; a < world.size(); ++a)
				for (const unsigned id : legEntries[a].nearIds)
				{
					if (id == startId || id == goalId || legacyOcc.count(id) != 0)
						continue;
					auto it = firstG.find(id);
					if (it == firstG.end())
						firstG.emplace(id, grp[a]);
					else if (it->second != grp[a])
						legacyGap.insert(id);
				}
		}

		// Build via OccupiedEpochCache + StampOccupiedEpochEntry.
		std::vector<OccupiedEpochBoxInput> inputs;
		inputs.reserve(world.size());
		for (const SynthBox& b : world)
		{
			OccupiedEpochBoxInput in;
			in.key = ObstacleCacheKey::Make(b.entIndex, b.serial, b.mnX, b.mnY, b.mnZ,
				b.mxX, b.mxY, b.mxZ, b.solidFlags, static_cast<float>(tightHalf));
			in.minsX = b.mnX; in.minsY = b.mnY; in.maxsX = b.mxX; in.maxsY = b.mxY;
			inputs.push_back(in);
		}
		bool epochHit = false;
		const OccupiedEpochEntry& entry = epochCache.GetOrBuild(
			inputs, tightHalf, forVehicle, forVehicle && wantGaps,
			[&](const std::size_t idx) -> const ObstacleAreaEntry& {
				return boxCache.GetOrCompute(inputs[idx].key, [&]() {
					return computeBoxEntry(world[idx], tightHalf, forVehicle);
				});
			},
			&epochHit);
		if (outEpochHit != nullptr)
			*outEpochHit = epochHit;

		std::set<unsigned> cachedOcc;
		std::set<unsigned> cachedGap;
		StampOccupiedEpochEntry(entry, startId, goalId, fromX, fromY, toX, toY,
			startBoxedIn, keepOutNearEnds, forVehicle && wantGaps,
			[&](const unsigned id) { cachedOcc.insert(id); },
			[&](const unsigned id) { return cachedOcc.count(id) != 0; },
			[&](const unsigned id) { cachedGap.insert(id); });

		Expect(cachedOcc == legacyOcc, "OccupiedEpochCache occupied set matches legacy 100%");
		Expect(cachedGap == legacyGap, "OccupiedEpochCache gap hotCost set matches legacy 100%");
		return !cachedGap.empty();
	};

	// First build without gaps, then upgrade same epoch to include gaps -> must match legacy & find gaps.
	bool hit = false;
	runAndCompare(96, true, false, 1, 500, 100.0f, 100.0f, 580.0f, 250.0f, false, 200.0f, &hit);
	Expect(!hit, "first epoch lookup is a miss");
	const bool foundGaps = runAndCompare(96, true, true, 1, 500, 100.0f, 100.0f, 1200.0f, 1200.0f, false, 200.0f, &hit);
	Expect(!hit, "upgrading entry with gap data counts as miss once");
	Expect(foundGaps, "true inter-group gap between boxes (0,1) and box 2 is detected");

	// Different query endpoints + startBoxedIn on unchanged world -> MUST be epoch HIT!
	runAndCompare(96, true, true, 10, 200, 260.0f, 250.0f, 950.0f, 750.0f, true, 240.0f, &hit);
	Expect(hit, "changed start/goal/startBoxedIn reuses cached epoch with 0 divergence");

	// Cycle 5 vehicle widths (64, 80, 96, 112, 128) across 4 rounds -> 4 new misses, then 100% hits (no LRU thrash).
	const int widths[5] = { 64, 80, 96, 112, 128 };
	const std::uint64_t missesBefore = epochCache.Misses();
	for (int round = 0; round < 4; ++round)
	{
		for (int w : widths)
		{
			runAndCompare(w, true, true, 1, 500, 100.0f, 100.0f, 1200.0f, 1200.0f, false, 200.0f, &hit);
			if (round >= 1)
				Expect(hit, "multi-width vehicle LRU hits on repeated rounds without thrashing");
		}
	}
	Expect(epochCache.Misses() == missesBefore + 4, "exact 4 misses for 4 unseen vehicle widths");

	// Mutate box 2 (moves away, breaking gap) -> automatic cache miss & exact updated result.
	world[2].mnX = 1200.0f;
	world[2].mxX = 1300.0f;
	const bool gapsAfterMove = runAndCompare(96, true, true, 1, 500, 100.0f, 100.0f, 1200.0f, 1200.0f, false, 200.0f, &hit);
	Expect(!hit, "obstacle movement invalidates epoch signature cleanly");
	Expect(!gapsAfterMove, "moving box 2 away clears gap penalty (boxes 0+1 remain 1 merged group)");
}

void TestVehiclePadCooldownTable()
{
	using namespace EmpiresPerf;

	VehiclePadCooldownTable tbl;
	const float t0 = 100.0f;
	const std::uint64_t ep1 = 0x12345678ULL;
	const float ox = 4370.0f;
	const float oy = 11732.0f;

	// Skip two unreachable pads alternately (#658 and #701): neither may overwrite the other!
	tbl.MarkSkipped(658, t0, 60.0f, ox, oy, ep1);
	tbl.MarkSkipped(701, t0 + 0.5f, 60.0f, ox + 10.0f, oy - 5.0f, ep1);
	Expect(tbl.ActiveCount(t0 + 1.0f, ox, oy, ep1) == 2, "both unreachable pads active simultaneously");

	// Simulate 200 alternating pad checks over 58 s -> 0 A* attempts allowed!
	int astarRetries = 0;
	for (int tick = 1; tick <= 200; ++tick)
	{
		const float now = t0 + 1.0f + tick * 0.28f; // up to t0 + 57.0 s
		const int cand = (tick % 2 == 0) ? 658 : 701;
		if (!tbl.IsSkipped(cand, now, ox + 50.0f, oy - 40.0f, ep1))
			++astarRetries;
	}
	Expect(astarRetries == 0, "0 A* retries across 2 alternating skipped pads within 60 s window");

	// Small movement (< 900 HU) preserves cooldown; large relocation (> 900 HU) invalidates it cleanly.
	Expect(tbl.IsSkipped(658, t0 + 10.0f, ox + 400.0f, oy, ep1), "400 HU move keeps pad skipped");
	Expect(!tbl.IsSkipped(658, t0 + 10.0f, ox + 950.0f, oy, ep1), "> 900 HU relocation releases pad skip");
	Expect(!tbl.IsSkipped(701, t0 + 10.0f, ox + 950.0f, oy, ep1), "> 900 HU relocation releases second pad skip");

	// World/obstacle epoch change (wall destroyed / gate opened) invalidates immediately.
	Expect(!tbl.IsSkipped(658, t0 + 10.0f, ox, oy, ep1 + 1ULL), "epoch change immediately releases pad skip");

	// Expiry after 60 s releases cleanly.
	Expect(!tbl.IsSkipped(658, t0 + 60.0f, ox, oy, ep1), "pad 658 released at 60 s expiry");
	Expect(tbl.IsSkipped(701, t0 + 60.0f, ox, oy, ep1), "pad 701 still skipped until t0 + 60.5 s");
	Expect(!tbl.IsSkipped(701, t0 + 60.6f, ox, oy, ep1), "pad 701 released after 60 s expiry");

	// Capacity eviction (> 6 slots) evicts earliest expiry without losing newer skipped pads.
	tbl.Clear();
	for (int k = 0; k < 8; ++k)
		tbl.MarkSkipped(800 + k, t0 + static_cast<float>(k), 60.0f, ox, oy, ep1);
	Expect(tbl.ActiveCount(t0 + 10.0f, ox, oy, ep1) == VehiclePadCooldownTable::kMaxSlots,
		"capacity capped cleanly at kMaxSlots");
	Expect(!tbl.IsSkipped(800, t0 + 10.0f, ox, oy, ep1), "oldest pad evicted on overflow");
	Expect(tbl.IsSkipped(807, t0 + 10.0f, ox, oy, ep1), "newest pad retained on overflow");

	// Clock rewind guard (map restart) safely invalidates stale timestamps.
	tbl.Clear();
	tbl.MarkSkipped(658, 500.0f, 60.0f, ox, oy, ep1);
	Expect(!tbl.IsSkipped(658, 10.0f, ox, oy, ep1), "clock rewind invalidates stale pad skip");
}

void TestVehiclePassEscalationAndUnreachableCache()
{
	using namespace EmpiresPerf;

	// 1. Pure topological island (e.g. dam plateau / disconnected courtyard): Pass 2/3 MUST be skipped.
	{
		VehiclePassEscalationInput in;
		in.passSucceeded = false;
		in.staticTopologicallyUnreachable = true;
		in.hasBlockedStartExits = true;
		in.anyBlockedStartExitUnvisited = true;
		in.sawStrictNarrowBlock = true;
		in.anyStrictNarrowTargetUnvisited = true;
		const VehiclePassEscalationResult r = EvaluateVehiclePassEscalation(in);
		Expect(!r.runDropStartBlocksPass && !r.runRelaxedNarrowPass && r.shortCircuitedTopological,
			"static topological island short-circuits Pass 2/3 immediately");
	}
	// 2. Closed component with no unvisited relaxable edges -> Pass 2/3 skipped.
	{
		VehiclePassEscalationInput in;
		in.passSucceeded = false;
		in.staticTopologicallyUnreachable = false;
		in.hasBlockedStartExits = true;
		in.anyBlockedStartExitUnvisited = false;
		in.sawStrictNarrowBlock = true;
		in.anyStrictNarrowTargetUnvisited = false; // narrow areas already visited via wide path
		const VehiclePassEscalationResult r = EvaluateVehiclePassEscalation(in);
		Expect(!r.runDropStartBlocksPass && !r.runRelaxedNarrowPass && r.shortCircuitedTopological,
			"all narrow/start-blocked targets already visited short-circuits Pass 2/3");
	}
	// 3. Building-blocked start exit -> Pass 2 MUST still escalate normally.
	{
		VehiclePassEscalationInput in;
		in.passSucceeded = false;
		in.staticTopologicallyUnreachable = false;
		in.hasBlockedStartExits = true;
		in.anyBlockedStartExitUnvisited = true;
		in.sawStrictNarrowBlock = false;
		in.anyStrictNarrowTargetUnvisited = false;
		const VehiclePassEscalationResult r = EvaluateVehiclePassEscalation(in);
		Expect(r.runDropStartBlocksPass && !r.runRelaxedNarrowPass && !r.shortCircuitedTopological,
			"building-blocked start exit escalates to Pass 2 normally");
	}
	// 4. Genuine narrow-choked corridor -> Pass 3 MUST still escalate normally.
	{
		VehiclePassEscalationInput in;
		in.passSucceeded = false;
		in.staticTopologicallyUnreachable = false;
		in.hasBlockedStartExits = false;
		in.anyBlockedStartExitUnvisited = false;
		in.sawStrictNarrowBlock = true;
		in.anyStrictNarrowTargetUnvisited = true;
		const VehiclePassEscalationResult r = EvaluateVehiclePassEscalation(in);
		Expect(!r.runDropStartBlocksPass && r.runRelaxedNarrowPass && !r.shortCircuitedTopological,
			"unvisited strict-narrow block escalates to relaxed narrow pass normally");
	}

	// 5. Epoch-coupled VehicleUnreachableCache: O(1) hit, partial subsumption, instant epoch invalidation.
	VehicleUnreachableCache cache;
	VehicleUnreachableKey key;
	key.startArea = 1001;
	key.goalArea = 2002;
	key.widthBucket = QuantizeVehicleWidthBucket(218.0f);
	key.waterDepthBucket = QuantizeVehicleWaterBucket(86.0f);
	key.maxClimbBucket = QuantizeVehicleClimbBucket(0.0f);
	key.flags = VehicleUnreachableKey::PackFlags(true, false, true);
	key.occupiedEpoch = 0xAAAA1111ULL;
	key.clipsEpoch = 0xBBBB2222ULL;
	key.blockGen = 7u;

	int outRes = -1;
	Expect(!cache.Lookup(key, 50.0f, -6307.0f, -10483.0f, 2887.0f, 709.0f, &outRes),
		"cold unreachable cache misses initially");
	cache.Remember(key, 5 /* VEHICLE_CLIP_BLOCKED */, 50.0f, 8.0f, -6307.0f, -10483.0f, 2887.0f, 709.0f);

	// Immediate follow-up query -> HIT with exact result!
	Expect(cache.Lookup(key, 52.0f, -6300.0f, -10480.0f, 2890.0f, 710.0f, &outRes) && outRes == 5,
		"repeat unreachable query hits cache in O(1) with exact failed PathResult");

	// allowPartial=true failure subsumes allowPartial=false query.
	VehicleUnreachableKey strictQuery = key;
	strictQuery.flags = VehicleUnreachableKey::PackFlags(false, false, true);
	Expect(cache.Lookup(strictQuery, 52.5f, -6307.0f, -10483.0f, 2887.0f, 709.0f, &outRes) && outRes == 5,
		"allowPartial=true cached failure subsumes allowPartial=false query");

	// allowPartial=false cached failure must NOT subsume allowPartial=true query.
	VehicleUnreachableKey strictOnly = strictQuery;
	strictOnly.goalArea = 3003;
	cache.Remember(strictOnly, 4 /* NO_PATH */, 50.0f, 8.0f, 0.0f, 0.0f, 5000.0f, 0.0f);
	VehicleUnreachableKey partialQuery = strictOnly;
	partialQuery.flags = VehicleUnreachableKey::PackFlags(true, false, true);
	Expect(!cache.Lookup(partialQuery, 52.5f, 0.0f, 0.0f, 5000.0f, 0.0f, &outRes),
		"allowPartial=false cached failure never blocks allowPartial=true query");

	// Instant epoch invalidations (occupiedEpoch, clipsEpoch, blockGen).
	VehicleUnreachableKey epOcc = key;
	epOcc.occupiedEpoch += 1ULL;
	Expect(!cache.Lookup(epOcc, 52.5f, -6307.0f, -10483.0f, 2887.0f, 709.0f, &outRes),
		"occupiedEpoch change invalidates unreachable cache immediately");

	VehicleUnreachableKey epClips = key;
	epClips.clipsEpoch += 1ULL;
	Expect(!cache.Lookup(epClips, 52.5f, -6307.0f, -10483.0f, 2887.0f, 709.0f, &outRes),
		"clipsEpoch change (gate/ramp clip toggle) invalidates unreachable cache immediately");

	VehicleUnreachableKey epBlock = key;
	epBlock.blockGen += 1u;
	Expect(!cache.Lookup(epBlock, 52.5f, -6307.0f, -10483.0f, 2887.0f, 709.0f, &outRes),
		"blockGen change invalidates unreachable cache immediately");

	// TTL expiry & partial-position tolerance check.
	Expect(!cache.Lookup(key, 58.1f, -6307.0f, -10483.0f, 2887.0f, 709.0f, &outRes),
		"expired unreachable entry misses cleanly");
	Expect(!cache.Lookup(key, 52.5f, -6000.0f, -10483.0f, 2887.0f, 709.0f, &outRes),
		"large start offset on allowPartial query misses for 800-HU progress faithfulness");

	// Allocation-free LRU eviction past 128 slots retains hot entries.
	cache.Clear();
	for (std::uint32_t i = 0; i < 160; ++i)
	{
		VehicleUnreachableKey k = key;
		k.startArea = 10000 + i;
		cache.Remember(k, 4, 100.0f, 8.0f, 0.0f, 0.0f, 1000.0f, 1000.0f);
		if (i == 50)
		{
			// Touch entry 10000 so it becomes MRU before overflow evictions.
			VehicleUnreachableKey hot = key;
			hot.startArea = 10000;
			Expect(cache.Lookup(hot, 101.0f, 0.0f, 0.0f, 1000.0f, 1000.0f, &outRes), "hot entry hits before overflow");
		}
	}
	Expect(cache.ActiveCount(102.0f) == VehicleUnreachableCache::kMaxSlots,
		"unreachable cache stays bounded at fixed 128 slots");
	VehicleUnreachableKey evicted = key;
	evicted.startArea = 10001;
	VehicleUnreachableKey keptHot = key;
	keptHot.startArea = 10000;
	Expect(!cache.Lookup(evicted, 102.0f, 0.0f, 0.0f, 1000.0f, 1000.0f, &outRes),
		"least-recently-used cold entry evicted cleanly");
	Expect(cache.Lookup(keptHot, 102.0f, 0.0f, 0.0f, 1000.0f, 1000.0f, &outRes),
		"touched MRU entry survives LRU eviction");
}

void TestVehicleReplanThrottle()
{
	using namespace EmpiresPerf;

	// Local turn / pivot recovery on existing route -> defer periodic replan.
	VehicleReplanThrottleInput in;
	in.hasRoute = true;
	in.inLocalTurnOrRecovery = true;
	in.speed = 15.0f;
	in.movedSinceLastReplan = 30.0f;
	in.elapsedSinceLastReplan = 4.0f;
	Expect(ShouldDeferVehiclePeriodicReplan(in), "defer periodic replan during local turn on existing route");

	// Stationary post-failure stall (e.g. #80 at speed=0, routeFailed=true) -> defer periodic replan.
	VehicleReplanThrottleInput failStall;
	failStall.hasRoute = false;
	failStall.routeFailed = true;
	failStall.speed = 0.0f;
	failStall.movedSinceLastReplan = 5.0f;
	failStall.elapsedSinceLastReplan = 4.0f;
	Expect(ShouldDeferVehiclePeriodicReplan(failStall), "defer periodic replan during stationary failed-route stall");

	// Genuine invalidations MUST bypass throttle immediately.
	VehicleReplanThrottleInput shifted = failStall;
	shifted.goalShifted = true;
	Expect(!ShouldDeferVehiclePeriodicReplan(shifted), "goal shift immediately allows replan");

	VehicleReplanThrottleInput walled = in;
	walled.wallOrQuarantineInvalidated = true;
	Expect(!ShouldDeferVehiclePeriodicReplan(walled), "wall/quarantine invalidation immediately allows replan");

	VehicleReplanThrottleInput epochChanged = failStall;
	epochChanged.epochChangedSinceLastReplan = true;
	Expect(!ShouldDeferVehiclePeriodicReplan(epochChanged), "epoch change immediately allows replan");

	VehicleReplanThrottleInput moved = failStall;
	moved.movedSinceLastReplan = 180.0f;
	Expect(!ShouldDeferVehiclePeriodicReplan(moved), "significant movement immediately allows replan");

	VehicleReplanThrottleInput fresh;
	fresh.hasRoute = false;
	fresh.routeFailed = false;
	Expect(!ShouldDeferVehiclePeriodicReplan(fresh), "first route plan is never deferred");
}
} // namespace

int main()
{
	TestPropKeyOwnedStringEqualityAndCollisions();
	TestSnapshotClassificationAndTracker();
	TestIncrementalObstacleCacheEquivalence();
	TestFrameHeavyBudget();
	TestRepairAimAndVehicleLookaheadCaches();
	TestOccupiedEpochCacheEquivalenceAndLru();
	TestVehiclePadCooldownTable();
	TestVehiclePassEscalationAndUnreachableCache();
	TestVehicleReplanThrottle();

	if (g_failures > 0)
	{
		std::fprintf(stderr, "bot_empires_perf_cache_test: %d FAILED\n", g_failures);
		return 1;
	}
	std::printf("bot_empires_perf_cache_test: PASS\n");
	return 0;
}
