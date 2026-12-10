// Offline unit tests for bot_empires_threat_map.h (lean 2D threat map, rcbot_empires_threat_map).
#include "bot_empires_threat_map.h"

#include <chrono>
#include <cstdio>
#include <memory>

namespace
{
using namespace EmpiresThreatMap;

int g_failures = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

bool Near(float a, float b, float eps = 1.0e-3f)
{
	return std::fabs(a - b) <= eps;
}

void TestEmptyAndBounds()
{
	auto map = std::make_unique<Map>();
	Expect(Near(Sample(*map, 0.0f, 0.0f), 0.0f), "empty map samples 0");
	Expect(Near(Sample(*map, 1.0e6f, 0.0f), 0.0f), "outside the world samples 0");
	Expect(Near(Sample(*map, NAN, 0.0f), 0.0f), "NaN position samples 0");
	AddSource(*map, SRC_INFANTRY, NAN, 0.0f, 0.0f, 10.0f);
	Expect(map->sources == 0, "NaN source is ignored");
	// A source at the world edge must not write outside the grid (ASan/UBSan would catch it).
	AddSource(*map, SRC_TURRET, 16380.0f, -16380.0f, 0.0f, 0.0f, 4000.0f);
	Expect(Sample(*map, 16000.0f, -16000.0f) > 0.0f, "edge source is stamped");
}

void TestFalloffAndChannels()
{
	auto map = std::make_unique<Map>();
	// Infantry at a cell centre: full weight there, soft into the neighbours, zero beyond the radius.
	const float cx = CellCentre(32), cy = CellCentre(32);
	AddSource(*map, SRC_INFANTRY, cx, cy, 0.0f, 10.0f);
	const float centre = Sample(*map, cx, cy);
	const float neighbour = Sample(*map, cx + kCellSize, cy);
	const float far = Sample(*map, cx + 3.0f * kCellSize, cy);
	Expect(Near(centre, kInfantryWeight), "infantry: full weight at its cell centre");
	Expect(neighbour > 0.0f && neighbour < centre, "infantry: soft falloff into the neighbour cell");
	Expect(Near(far, 0.0f), "infantry: nothing beyond its radius");
	Expect(Near(Sample(*map, cx, cy, CH_VEHICLE), 0.0f), "infantry does not touch the vehicle channel");
	// Bilinear sampling: halfway between two centres is the mean of both.
	Expect(Near(Sample(*map, cx + 0.5f * kCellSize, cy), 0.5f * (centre + neighbour)), "bilinear between centres");

	AddSource(*map, SRC_VEHICLE, cx, cy, 0.0f, 20.0f);
	Expect(Near(Sample(*map, cx, cy, CH_VEHICLE), kVehicleWeight), "vehicle goes to the vehicle channel");
	Expect(Near(Sample(*map, cx, cy), kInfantryWeight + kVehicleWeight), "channels add up in total");
	Expect(Near(map->peak, kInfantryWeight + kVehicleWeight), "peak tracks the hottest cell");
	Expect(map->sources == 2, "source count");
	map->Clear();
	Expect(Near(Sample(*map, cx, cy), 0.0f) && map->sources == 0 && Near(map->peak, 0.0f), "Clear empties the map");
}

void TestAgeing()
{
	Expect(Near(AgeFactor(0.0f, 10.0f), 1.0f), "fresh contact full weight");
	Expect(Near(AgeFactor(10.0f, 10.0f), kMinAgeFactor), "contact at its TTL keeps the minimum weight");
	Expect(Near(AgeFactor(50.0f, 10.0f), kMinAgeFactor), "age clamps at the TTL");
	Expect(Near(AgeFactor(5.0f, 0.0f), 1.0f), "no TTL means no ageing");
	auto map = std::make_unique<Map>();
	const float cx = CellCentre(10), cy = CellCentre(10);
	AddSource(*map, SRC_VEHICLE, cx, cy, 20.0f, 20.0f);
	Expect(Near(Sample(*map, cx, cy, CH_VEHICLE), kVehicleWeight * kMinAgeFactor), "old vehicle contact half weight");
}

void TestCoverRanking()
{
	// Two cover spots of equal path length: the one away from the enemy tank wins after the threat cost.
	auto map = std::make_unique<Map>();
	AddSource(*map, SRC_VEHICLE, 0.0f, 0.0f, 0.0f, 20.0f);
	const float towardTank = Sample(*map, 300.0f, 0.0f);
	const float awayFromTank = Sample(*map, 1700.0f, 0.0f);
	Expect(towardTank > awayFromTank, "spot near the tank is more dangerous");
	Expect(250.0f + CoverThreatCost(awayFromTank) < 250.0f + CoverThreatCost(towardTank), "threat cost ranks away spot first");
	Expect(Near(CoverThreatCost(-1.0f), 0.0f), "negative threat costs nothing");
	Expect(RetreatWorthIt(2.0f, 1.0f), "retreat when the spot is clearly safer");
	Expect(!RetreatWorthIt(1.0f, 0.8f), "no retreat for a marginal gain");
}

void TestBlocks()
{
	auto map = std::make_unique<Map>();
	const float tx = CellCentre(40), ty = CellCentre(20);
	AddSource(*map, SRC_VEHICLE, tx, ty, 0.0f, 20.0f);
	Expect(Sample(*map, tx + 200.0f, ty, CH_VEHICLE) >= kVehicleBlockThreshold, "engineer next to a tank is above the threshold");
	Expect(Sample(*map, tx + 1500.0f, ty, CH_VEHICLE) < kVehicleBlockThreshold, "1500 HU away is below the threshold");

	Block out;
	Expect(!BuildingBlocked(*map, 526, tx, ty + 1000.0f, 100.0f, out), "no mark, not blocked");
	MarkBlock(*map, 526, tx + 200.0f, ty, 100.0f);
	Expect(BuildingBlocked(*map, 526, tx, ty + 1000.0f, 110.0f, out) && out.building == 526, "own mark blocks");
	Expect(BuildingBlocked(*map, 527, tx + 300.0f, ty, 110.0f, out), "building next to the mark is blocked too");
	Expect(!BuildingBlocked(*map, 528, tx + 3000.0f, ty, 110.0f, out), "far building stays free");
	Expect(ActiveBlocks(*map, 110.0f) == 1, "one active mark");

	// After the minimum it holds only while the vehicle is still known there.
	Expect(BuildingBlocked(*map, 526, 0.0f, 0.0f, 100.0f + kBlockMinSeconds + 5.0f, out), "vehicle still known: holds");
	map->Clear();
	Expect(BuildingBlocked(*map, 526, 0.0f, 0.0f, 100.0f + kBlockMinSeconds - 1.0f, out), "minimum hold without vehicle");
	Expect(!BuildingBlocked(*map, 526, 0.0f, 0.0f, 100.0f + kBlockMinSeconds + 1.0f, out), "vehicle gone: released");
	AddSource(*map, SRC_VEHICLE, tx, ty, 0.0f, 20.0f);
	Expect(!BuildingBlocked(*map, 526, 0.0f, 0.0f, 100.0f + kBlockMaxSeconds + 1.0f, out), "hard maximum releases it");

	// Refresh keeps the start; a full table replaces the oldest mark.
	map->Reset();
	AddSource(*map, SRC_VEHICLE, tx, ty, 0.0f, 20.0f);
	MarkBlock(*map, 600, tx, ty, 10.0f);
	MarkBlock(*map, 600, tx + 50.0f, ty, 20.0f);
	Expect(ActiveBlocks(*map, 21.0f) == 1 && Near(map->blocks[0].since, 10.0f) && Near(map->blocks[0].pos[0], tx + 50.0f),
		"refresh moves the mark, keeps its start");
	for (int b = 0; b < kMaxBlocks; ++b)
		MarkBlock(*map, 700 + b, tx, ty, 30.0f + b);
	bool has600 = false;
	for (const Block& b : map->blocks)
		has600 = has600 || b.building == 600;
	Expect(!has600, "full table drops the oldest mark");
	MarkBlock(*map, 0, tx, ty, 40.0f);
	MarkBlock(*map, -5, tx, ty, 40.0f);
	Expect(ActiveBlocks(*map, 41.0f) == kMaxBlocks, "invalid building index is ignored");
}

void TestUpdateCost()
{
	// Worst case per team and update: 32 contacts (incl. lvl3 turrets), 4 hot zones, 8 damage events.
	auto map = std::make_unique<Map>();
	constexpr int kRounds = 200;
	const auto start = std::chrono::steady_clock::now();
	for (int r = 0; r < kRounds; ++r)
	{
		map->Clear();
		for (int i = 0; i < 32; ++i)
		{
			const float x = -6000.0f + 400.0f * i, y = 3000.0f - 150.0f * i;
			const SourceKind kind = i % 8 == 0 ? SRC_TURRET : (i % 5 == 0 ? SRC_VEHICLE : (i % 7 == 0 ? SRC_APC : SRC_INFANTRY));
			AddSource(*map, kind, x, y, 2.0f, 10.0f, kind == SRC_TURRET ? 4000.0f : 0.0f);
		}
		for (int z = 0; z < 4; ++z)
			AddSource(*map, SRC_HOT_ZONE, 1000.0f * z, 0.0f, 0.0f, 0.0f, 1200.0f);
		for (int d = 0; d < 8; ++d)
			AddSource(*map, SRC_OWN_DAMAGE, -2000.0f, 500.0f * d, 0.0f, 0.0f);
	}
	const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / kRounds;
	std::printf("threat map worst-case update: %.1f us (cells %d, sources %d, hot>=1: %d)\n", us, kCellCount,
		map->sources, HotCells(*map, 1.0f));
	// Generous bound so a loaded CI machine does not flake; the target in game is well under 1 ms.
	Expect(us < 5000.0, "worst-case update well under 5 ms");
	Expect(map->sources == 44, "all worst-case sources stamped");
}
void TestVehicleDangerMemory()
{
	VehicleDangerMemory mem;
	Expect(RecordVehicleLoss(mem, 1000.0f, 2000.0f, 0.0f, 501, 100.0f),
		"28c-1 records first destroyed friendly vehicle");
	Expect(!RecordVehicleLoss(mem, 1000.0f, 2000.0f, 0.0f, 501, 102.0f),
		"28c-2 deduplicates repeated reports for same vehicle index within 10 s");
	const float wFresh = VehicleDangerDecayWeight(mem.slots[0], 100.0f);
	const float wMid = VehicleDangerDecayWeight(mem.slots[0], 190.0f);
	const float wExpired = VehicleDangerDecayWeight(mem.slots[0], 290.0f);
	Expect(wFresh > 1.49f && wMid > 0.7f && wMid < wFresh && wExpired == 0.0f,
		"28c-3 vehicle loss danger decays smoothly over 180 s and expires");

	// Second loss within merge radius stacks weight up to kVehicleLossMaxWeight and refreshes TTL.
	Expect(RecordVehicleLoss(mem, 1200.0f, 2100.0f, 0.0f, 502, 130.0f),
		"28c-4 nearby loss merges into existing slot");
	Expect(mem.slots[0].weight > 2.4f && mem.slots[0].weight <= kVehicleLossMaxWeight && !mem.slots[1].active(130.0f),
		"28c-5 merged slot stacks weight without duplicating slots");
	Expect(RecordVehicleLoss(mem, 4000.0f, -1000.0f, 0.0f, 503, 135.0f),
		"28c-6 distant loss opens a separate slot");
	Expect(mem.slots[1].active(135.0f), "28c-7 distant loss occupies slot 1");
}

void TestUpgradedTurretThreats()
{
	// TODO 74 (Wave 3A): Class matching (incl. map-placed NF/BE turrets), Lv1/2/3 scaling,
	// multi-slot threat registry, proactive LOS cover, retreat termination, and Grenadier weapon choice.
	Expect(IsEmpiresMgTurretClass("emp_building_mgturret") &&
		IsEmpiresMgTurretClass("emp_building_nf_mgturret") &&
		IsEmpiresMgTurretClass("emp_building_imp_mgturret") &&
		!IsEmpiresMgTurretClass("emp_building_mgturret_physbox") &&
		!IsEmpiresMgTurretClass("emp_building_mlturret"),
		"TODO74-1 MG turret class helper matches player- and map-placed turrets, rejects physbox/ML");
	Expect(IsEmpiresMlTurretClass("emp_building_mlturret") &&
		IsEmpiresMlTurretClass("emp_building_nf_mlturret") &&
		IsEmpiresMlTurretClass("emp_building_imp_mlturret") &&
		!IsEmpiresMlTurretClass("emp_building_mgturret"),
		"TODO74-2 ML turret class helper matches player- and map-placed turrets");

	Expect(TurretLevelFromModel("models/NF/turrets/mg_lvl1/nf_turret_mg_lvl1.mdl") == 1 &&
		TurretLevelFromModel("models/NF/turrets/mg_lvl2/nf_turret_mg_lvl2.mdl") == 2 &&
		TurretLevelFromModel("models/imperial/turrets/mg_lvl3/imp_turret_mg_lvl3.mdl") == 3 &&
		TurretLevelFromModel(nullptr) == 1,
		"TODO74-3 TurretLevelFromModel parses Lv1/Lv2/Lv3 cleanly");
	Expect(Near(MgTurretRangeForLevel(1), 2000.0f) &&
		Near(MgTurretRangeForLevel(2), 3000.0f) &&
		Near(MgTurretRangeForLevel(3), 4000.0f) &&
		Near(MlTurretRangeForLevel(1), 4500.0f) &&
		Near(MlTurretRangeForLevel(2), 4750.0f) &&
		Near(MlTurretRangeForLevel(3), 5000.0f),
		"TODO74-4 MG and ML turret ranges match scripts_000.vpk");

	// Threat map weight scales up with Lv2 (3.5) and Lv3 (5.0) vs Lv1 (2.5).
	auto m1 = std::make_unique<Map>();
	auto m2 = std::make_unique<Map>();
	auto m3 = std::make_unique<Map>();
	const float cx = CellCentre(32), cy = CellCentre(32);
	AddSource(*m1, SRC_TURRET, cx, cy, 0.0f, 0.0f, kMgTurretRangeLv1);
	AddSource(*m2, SRC_TURRET, cx, cy, 0.0f, 0.0f, kMgTurretRangeLv2);
	AddSource(*m3, SRC_TURRET, cx, cy, 0.0f, 0.0f, kMgTurretRangeLv3);
	Expect(Near(Sample(*m1, cx, cy), kTurretWeight) &&
		Near(Sample(*m2, cx, cy), kTurretWeightLv2) &&
		Near(Sample(*m3, cx, cy), kTurretWeightLv3),
		"TODO74-5 threat map scales turret weight by Lv1/Lv2/Lv3 (2.5 / 3.5 / 5.0)");
	Expect(Sample(*m1, cx + 2600.0f, cy) == 0.0f &&
		Sample(*m2, cx + 2600.0f, cy) > 0.0f &&
		Sample(*m3, cx + 3400.0f, cy) > 0.5f,
		"TODO74-6 Lv2/Lv3 turrets project real danger at 2600-3400 HU");

	// Multi-slot team turret threat table: Lv3 never evicted by Lv1 when full, upgrades in place.
	TurretThreatEntry slots[kMaxTeamTurretThreats];
	Expect(UpsertTurretThreat(slots, kMaxTeamTurretThreats, 267, 0.0f, 0.0f, 0.0f, 4000.0f, 3, 100.0f, true) == 0,
		"TODO74-7a inserts Lv3 turret in slot 0");
	UpsertTurretThreat(slots, kMaxTeamTurretThreats, 268, 1000.0f, 0.0f, 0.0f, 3000.0f, 2, 110.0f, false);
	UpsertTurretThreat(slots, kMaxTeamTurretThreats, 269, 2000.0f, 0.0f, 0.0f, 3000.0f, 2, 120.0f, false);
	UpsertTurretThreat(slots, kMaxTeamTurretThreats, 270, 3000.0f, 0.0f, 0.0f, 4000.0f, 3, 130.0f, true);
	Expect(UpsertTurretThreat(slots, kMaxTeamTurretThreats, 271, 4000.0f, 0.0f, 0.0f, 2000.0f, 1, 150.0f, false) < 0,
		"TODO74-7b Lv1 turret never evicts Lv2/Lv3 turrets from full table");
	Expect(UpsertTurretThreat(slots, kMaxTeamTurretThreats, 268, 1000.0f, 0.0f, 0.0f, 4000.0f, 3, 160.0f, true) == 1 &&
		slots[1].level == 3 && Near(slots[1].range, 4000.0f) && slots[1].confirmedHit,
		"TODO74-7c existing turret upgrades Lv2->Lv3 in place");

	// Proactive cover & LOS-cover preference.
	Expect(ShouldTriggerProactiveTurretCover(3, 4000.0f, 4015.0f, true, false, false) &&
		!ShouldTriggerProactiveTurretCover(3, 4000.0f, 4050.0f, true, false, false),
		"TODO74-8 Lv3 triggers proactive cover up to 4020 HU with LOS without nudging Grenadiers at 4050 HU");
	Expect(ShouldTriggerProactiveTurretCover(2, 3000.0f, 2900.0f, true, false, false) &&
		!ShouldTriggerProactiveTurretCover(2, 3000.0f, 3200.0f, true, false, false),
		"TODO74-9 Lv2 triggers proactive cover inside 3000 HU with LOS, not outside");
	Expect(!ShouldTriggerProactiveTurretCover(3, 4000.0f, 2000.0f, false, false, false) &&
		!ShouldTriggerProactiveTurretCover(3, 4000.0f, 2000.0f, true, true, false) &&
		!ShouldTriggerProactiveTurretCover(3, 4000.0f, 2000.0f, true, false, true) &&
		!ShouldTriggerProactiveTurretCover(1, 2000.0f, 1500.0f, true, false, false),
		"TODO74-10 proactive cover respects LOS, vehicle, higher action owner, and Lv1 reactivity");
	Expect(ShouldPreferLosCoverOverExit(2200.0f, 4000.0f, 3) &&
		!ShouldPreferLosCoverOverExit(3700.0f, 4000.0f, 3),
		"TODO74-11 deep inside Lv3 prefers local LOS cover; near rim steps directly outside");

	// Retreat termination (fixes 12,000 HU timeout bug when already outside range).
	Expect(std::strcmp(TurretRetreatEndReason(12124.0f, 13283.0f, 4000.0f, false, false, false, 10.0f, 20.0f), "outside") == 0,
		"TODO74-12 bot already outside range + 150 ends retreat immediately even with active schedule");
	Expect(std::strcmp(TurretRetreatEndReason(180.0f, 2400.0f, 4000.0f, true, false, false, 10.0f, 20.0f), "cover") == 0,
		"TODO74-13 LOS-cover retreat ends cleanly once LOS is broken near cover spot");
	Expect(TurretRetreatEndReason(400.0f, 2400.0f, 4000.0f, true, true, false, 10.0f, 20.0f) == nullptr,
		"TODO74-14 keeps retreating while still exposed in LOS and far from cover");

	// Grenadier counter-weapon decision.
	Expect(DecideGrenadierTurretWeapon(3, 4000.0f, 4500.0f, true, true, 4050.0f, 0, false) == GrenadierTurretWeapon::RPG,
		"TODO74-15 Lv3 chooses beam-guided RPG first even without personal hitBy");
	Expect(DecideGrenadierTurretWeapon(3, 4000.0f, 4500.0f, true, false, 4400.0f, 0, false) == GrenadierTurretWeapon::MORTAR,
		"TODO74-16 Lv3 uphill mortar fallback works when no RPG ammo");
	Expect(DecideGrenadierTurretWeapon(2, 3000.0f, 3500.0f, true, true, 4050.0f, 0, false) == GrenadierTurretWeapon::MORTAR &&
		DecideGrenadierTurretWeapon(2, 3000.0f, 3500.0f, true, true, 4050.0f, 2, false) == GrenadierTurretWeapon::RPG,
		"TODO74-17 Lv2 uses mortar first then falls back to RPG without personal hitBy");
	Expect(DecideGrenadierTurretWeapon(1, 2000.0f, 15783.0f, true, true, 4050.0f, 0, false) == GrenadierTurretWeapon::NONE &&
		DecideGrenadierTurretWeapon(3, 4000.0f, 7000.0f, true, true, 4050.0f, 0, false) == GrenadierTurretWeapon::NONE,
		"TODO74-18 cross-map Grenadiers beyond 4200/6500 HU do not hike across the entire map");
}
} // namespace

int main()
{
	TestEmptyAndBounds();
	TestFalloffAndChannels();
	TestAgeing();
	TestCoverRanking();
	TestBlocks();
	TestUpdateCost();
	TestVehicleDangerMemory();
	TestUpgradedTurretThreats();
	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d threat map test(s) failed\n", g_failures);
		return 1;
	}
	std::printf("threat map tests passed\n");
	return 0;
}
