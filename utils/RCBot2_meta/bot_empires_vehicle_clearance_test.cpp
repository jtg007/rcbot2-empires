#include <cstdio>
#include <cstdlib>

#include "bot_empires_vehicle_clearance.h"

using namespace EmpiresVehicleClearance;

namespace
{

int g_failed = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failed;
	}
}

void TestAllChassisClearCrossroadsGates()
{
	// Every single NF and BE ground chassis (including Heavy Tanks and CVs) MUST pass
	// through emp_crossroads East & West Gates (verified 256 HU clearance).
	const int allChassis[] = { 0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 15, 16 };
	for (int ch : allChassis)
	{
		const ChassisHeightSpec spec = SpecForChassis(ch);
		Expect(spec.chassis == ch, "spec chassis id matches");
		Expect(spec.RequiredClearanceAboveGround() > 70.0f, "positive clearance height");
		Expect(CeilingClearForChassis(kCrossroadsGateClearance, ch),
			"all chassis clear emp_crossroads 256 HU gate arches");
		Expect(spec.RequiredClearanceAboveGround() <= kCrossroadsGateClearance - 20.0f,
			"at least 20 HU margin under Crossroads gates");
	}
}

void TestStreetsoffireOverhangHeavyVsJeep()
{
	// emp_streetsoffire NF exit sloped concrete overhang (b#5428..5430): 212 HU clearance.
	// NF Heavy Tank (ch=5, req=218 HU) detects low-clearance BEFORE entering and blocks/reroutes.
	// NF Jeep (ch=0, req=94 HU) and BE Jeep (ch=8, req=83 HU) pass unhindered!
	Expect(!CeilingClearForChassis(kStreetsoffireNfExitOverhang, 5),
		"NF Heavy (218 HU) rejects 212 HU emp_streetsoffire NF exit overhang");
	Expect(CeilingClearForChassis(kStreetsoffireNfExitOverhang, 0),
		"NF Jeep (94 HU) passes 212 HU emp_streetsoffire NF exit overhang");
	Expect(CeilingClearForChassis(kStreetsoffireNfExitOverhang, 8),
		"BE Jeep (83 HU) passes 212 HU emp_streetsoffire NF exit overhang");

	// Mid-map emp_streetsoffire concrete overpasses (192 HU & 144 HU):
	// Both NF Heavy (218 HU) and BE Heavy (196 HU) reject 192 HU & 144 HU underpasses,
	// while both Jeeps (94 HU, 83 HU) pass cleanly!
	Expect(!CeilingClearForChassis(kStreetsoffireUnderpassMid, 5),
		"NF Heavy rejects 192 HU overpass");
	Expect(!CeilingClearForChassis(kStreetsoffireUnderpassMid, 13),
		"BE Heavy rejects 192 HU overpass");
	Expect(!CeilingClearForChassis(kStreetsoffireOverpassLow, 13),
		"BE Heavy rejects 144 HU overpass");
	Expect(!CeilingClearForChassis(kStreetsoffireOverpassLow, 1),
		"NF APC rejects 144 HU overpass");
	Expect(CeilingClearForChassis(kStreetsoffireOverpassLow, 0),
		"NF Jeep passes 144 HU overpass");
	Expect(CeilingClearForChassis(kStreetsoffireOverpassLow, 8),
		"BE Jeep passes 144 HU overpass");
}

void TestNavEdgeCeilingAndEscape()
{
	const float nfHeavyReq = RequiredClearanceForChassis(5);  // 218 HU
	const float nfJeepReq = RequiredClearanceForChassis(0);   // 94 HU

	// Entering low overhang (180 HU) from open sky (320 HU): blocked for Heavy, open for Jeep.
	Expect(NavEdgeBlockedByCeiling(kMaxCeilingProbeHeight, 180.0f, nfHeavyReq),
		"Heavy blocked entering 180 HU overhang from open sky");
	Expect(!NavEdgeBlockedByCeiling(kMaxCeilingProbeHeight, 180.0f, nfJeepReq),
		"Jeep allowed entering 180 HU overhang from open sky");

	// Escaping back out from 180 HU underpass to open sky (320 HU): allowed even for Heavy!
	Expect(!NavEdgeBlockedByCeiling(180.0f, kMaxCeilingProbeHeight, nfHeavyReq),
		"Heavy allowed to escape out of low overhang to open sky");

	// Going deeper/flat under a low overhang (180 -> 175 or 180 -> 180): blocked for Heavy.
	Expect(NavEdgeBlockedByCeiling(180.0f, 175.0f, nfHeavyReq),
		"Heavy blocked driving deeper into lower overhang");
	Expect(NavEdgeBlockedByCeiling(180.0f, 180.0f, nfHeavyReq),
		"Heavy blocked continuing flat under low overhang");

	// Entering Crossroads 256 HU gate from open sky: allowed for NF Heavy & NF CV.
	Expect(!NavEdgeBlockedByCeiling(kMaxCeilingProbeHeight, kCrossroadsGateClearance, nfHeavyReq),
		"NF Heavy passes Crossroads 256 HU gate");
	Expect(!NavEdgeBlockedByCeiling(kMaxCeilingProbeHeight, kCrossroadsGateClearance,
		RequiredClearanceForChassis(16)), "NF CV passes Crossroads 256 HU gate");
}

void TestHeightScopedEdgeBlocking()
{
	// NF Heavy hits local low-clearance overhang -> blocks edge for >= 210 HU vehicles.
	const float blockMinH = LowClearanceBlockMinHeight(RequiredClearanceForChassis(5));
	Expect(blockMinH > 200.0f && blockMinH < 218.0f, "NF Heavy blockMinHeight is ~210 HU");

	// Blocks NF Heavy (218 HU), NF Medium (224 HU), NF CV (230 HU).
	Expect(EdgeBlockAppliesToHeight(blockMinH, RequiredClearanceForChassis(5)),
		"low-clearance edge block stops NF Heavy from re-approaching");
	Expect(EdgeBlockAppliesToHeight(blockMinH, RequiredClearanceForChassis(3)),
		"low-clearance edge block stops NF Medium");
	Expect(EdgeBlockAppliesToHeight(blockMinH, RequiredClearanceForChassis(16)),
		"low-clearance edge block stops NF CV");

	// Flat Jeeps (94 HU, 83 HU) & NF Light (164 HU) can still use the underpass!
	Expect(!EdgeBlockAppliesToHeight(blockMinH, RequiredClearanceForChassis(0)),
		"NF Jeep ignores Heavy-Tank low-clearance edge block");
	Expect(!EdgeBlockAppliesToHeight(blockMinH, RequiredClearanceForChassis(8)),
		"BE Jeep ignores Heavy-Tank low-clearance edge block");
	Expect(!EdgeBlockAppliesToHeight(blockMinH, RequiredClearanceForChassis(2)),
		"NF Light ignores 210 HU Heavy-Tank low-clearance edge block");

	// Non-height general obstacle block (minHeight = 0) still blocks ALL vehicles.
	Expect(EdgeBlockAppliesToHeight(0.0f, RequiredClearanceForChassis(0)),
		"general obstacle block applies to Jeep");
	Expect(EdgeBlockAppliesToHeight(0.0f, RequiredClearanceForChassis(5)),
		"general obstacle block applies to Heavy");
}

void TestLocalHullVsRoofProbesAndSweep()
{
	// Simulated approach to emp_streetsoffire overhang: hull ray at +42 HU sees open road (1.0),
	// turret/roof ray at +219 HU hits concrete overhang at fraction 0.35!
	Expect(IsLowClearanceHit(1.0f, 0.35f), "detects low-clearance when roof hits before hull");
	Expect(CombineHullAndRoofFraction(1.0f, 0.35f) < 0.36f,
		"combined clearance caps at roof hit distance");

	// Normal vertical wall hits both hull (0.40) and roof (0.40): NOT a low-clearance overhang.
	Expect(!IsLowClearanceHit(0.40f, 0.40f), "vertical wall is not classified as low-clearance");

	// Open road (1.0, 1.0): not low-clearance.
	Expect(!IsLowClearanceHit(1.0f, 1.0f), "open road is clear");

	// NF Heavy standing on road (-270) has origin at -277 (groundDeltaZ = +7), hull obbMaxZ = 156.1.
	// Hull sweep top must expand from 156.1 up to 7 + 218 = 225 HU above origin!
	const float heavyTop = HullSweepTopFromOrigin(5, 7.0f, 156.1f, 37.0f);
	Expect(heavyTop >= 224.9f && heavyTop <= 225.1f,
		"NF Heavy hull sweep top reaches full turret+pad height (225 HU above origin)");

	// BE Jeep standing on road (groundDeltaZ = -4), hull obbMaxZ = 66.9 -> top = -4 + 83 = 79 HU.
	const float jeepTop = HullSweepTopFromOrigin(8, -4.0f, 66.9f, 26.0f);
	Expect(jeepTop >= 78.9f && jeepTop <= 79.1f,
		"BE Jeep hull sweep top stays compact (79 HU above origin)");

	// Height quantization separates Jeep from Heavy so unreachable cache never cross-poisons!
	Expect(QuantizeHeightBucket(RequiredClearanceForChassis(0)) !=
		QuantizeHeightBucket(RequiredClearanceForChassis(5)),
		"Jeep and Heavy quantize to distinct height cache buckets");
}

// Run 20261227-203928: a NF Heavy closed every exit of its own area and parked for five minutes.
void TestOverhangWatchFreesTrappedVehicle()
{
	OverhangWatch w;
	Expect(w.MayBlock(100.0f), "first overhang may close an edge");
	w.OnBlocked(100.0f);
	Expect(!w.MayBlock(100.5f) && w.MayBlock(101.0f), "one block per second, not one per tick");
	Expect(w.MayRelease(101.0f), "no route: the blocks may go");
	w.OnReleased(101.0f);
	Expect(!w.MayBlock(120.0f), "no new block while driving out");
	Expect(!w.MayRelease(110.0f), "no release loop when something else closes the way");
	Expect(w.MayBlock(121.5f) && w.MayRelease(121.5f), "normal again after the way out");
}

} // namespace

int main()
{
	TestOverhangWatchFreesTrappedVehicle();
	TestAllChassisClearCrossroadsGates();
	TestStreetsoffireOverhangHeavyVsJeep();
	TestNavEdgeCeilingAndEscape();
	TestHeightScopedEdgeBlocking();
	TestLocalHullVsRoofProbesAndSweep();

	if (g_failed != 0)
	{
		std::fprintf(stderr, "bot_empires_vehicle_clearance_test: %d FAILED\n", g_failed);
		return 1;
	}
	std::printf("bot_empires_vehicle_clearance_test: all tests passed\n");
	return 0;
}
