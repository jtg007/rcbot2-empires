// Offline unit tests for EmpiresEngineerSurface (Etappe B1):
// - Straight-to-nearest OBB surface standpoints from arbitrary directions & rotations
// - Deterministic teammate spacing along perimeter (Rainbowroad NF-VF 11-HU regression)
// - +80 HU roof/strut elevation rejection (BE-Rax #195 z=336 regression)
// - VF/Pad active vehicle lane exclusion
// - Fire-proof repair contact classification & guaranteed edge/sector rotation on dead beam
#include "bot_empires_engineer_surface.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

using namespace EmpiresEngineerSurface;

namespace
{
void Require(bool condition, const char* message)
{
	if (!condition)
	{
		std::cerr << "FAIL: " << message << "\n";
		std::exit(1);
	}
}

BuildingObb MakeNfVf(float ox, float oy, float oz, float yawDeg)
{
	BuildingObb obb;
	obb.originX = ox;
	obb.originY = oy;
	obb.originZ = oz;
	obb.yawDeg = yawDeg;
	obb.minX = -414.0f;
	obb.maxX = 920.0f;
	obb.minY = -828.0f;
	obb.maxY = 828.0f;
	obb.minZ = 0.0f;
	obb.maxZ = 320.0f;
	return obb;
}

BuildingObb MakeBeBarracks(float ox, float oy, float oz, float yawDeg)
{
	BuildingObb obb;
	obb.originX = ox;
	obb.originY = oy;
	obb.originZ = oz;
	obb.yawDeg = yawDeg;
	obb.minX = -560.0f;
	obb.maxX = 560.0f;
	obb.minY = -378.0f;
	obb.maxY = 378.0f;
	obb.minZ = 0.0f;
	obb.maxZ = 220.0f;
	return obb;
}

StandProbeResult FlatClearProbe(const SurfaceCandidate& cand, float groundZ)
{
	StandProbeResult r;
	r.valid = true;
	r.standPos = {
		cand.wallWorld.x + cand.normalWorldX * 32.0f,
		cand.wallWorld.y + cand.normalWorldY * 32.0f,
		groundZ
	};
	r.aimPos = { cand.wallWorld.x, cand.wallWorld.y, groundZ + 48.0f };
	r.groundNormalZ = 1.0f;
	r.inWater = false;
	r.hitsBuilding = true;
	return r;
}

void TestStraightToNearestFromAllDirections()
{
	const BuildingObb vf = MakeNfVf(0.0f, 0.0f, 256.0f, 0.0f);
	auto probe = [&](const SurfaceCandidate& c) { return FlatClearProbe(c, 256.0f); };

	// North approach (+Y wall, face 1): directly projects to x=150, y=828+32=860.
	{
		StandSpotSelectionRequest req;
		req.obb = vf;
		req.kind = BuildingSurfaceKind::VehicleFactory;
		req.approachPos = { 150.0f, 1500.0f, 256.0f };
		req.buildingBaseZ = 256.0f;
		const StandSpotSelectionResult res = SelectBestSurfaceStandSpot(req, probe);
		Require(res.found && res.face == 1, "NEAR-1 North approach picks +Y facing wall");
		Require(std::fabs(res.standPos.x - 150.0f) < 5.0f && std::fabs(res.standPos.y - 860.0f) < 5.0f,
			"NEAR-1b North approach lands straight on nearest point without walking around VF");
	}

	// South approach (-Y wall, face 3): projects straight to x=-200, y=-860.
	{
		StandSpotSelectionRequest req;
		req.obb = vf;
		req.kind = BuildingSurfaceKind::VehicleFactory;
		req.approachPos = { -200.0f, -1400.0f, 256.0f };
		req.buildingBaseZ = 256.0f;
		const StandSpotSelectionResult res = SelectBestSurfaceStandSpot(req, probe);
		Require(res.found && res.face == 3, "NEAR-2 South approach picks -Y facing wall");
		Require(std::fabs(res.standPos.x + 200.0f) < 5.0f && std::fabs(res.standPos.y + 860.0f) < 5.0f,
			"NEAR-2b South approach lands straight on nearest point");
	}

	// West / Rear approach (-X wall, face 2): projects straight to x=-446, y=100.
	{
		StandSpotSelectionRequest req;
		req.obb = vf;
		req.kind = BuildingSurfaceKind::VehicleFactory;
		req.approachPos = { -1100.0f, 100.0f, 256.0f };
		req.buildingBaseZ = 256.0f;
		const StandSpotSelectionResult res = SelectBestSurfaceStandSpot(req, probe);
		Require(res.found && res.face == 2, "NEAR-3 West approach picks -X rear wall");
		Require(std::fabs(res.standPos.x + 446.0f) < 5.0f && std::fabs(res.standPos.y - 100.0f) < 5.0f,
			"NEAR-3b West approach lands straight on nearest point");
	}

	// East / Front-center approach (+X VF ramp mouth): MUST stay outside the +/-240 HU vehicle
	// exit lane and pick the nearest flanking front wall segment (|y| > 240 HU).
	{
		StandSpotSelectionRequest req;
		req.obb = vf;
		req.kind = BuildingSurfaceKind::VehicleFactory;
		req.approachPos = { 1600.0f, 10.0f, 256.0f };
		req.buildingBaseZ = 256.0f;
		const StandSpotSelectionResult res = SelectBestSurfaceStandSpot(req, probe);
		Require(res.found && res.face == 0, "NEAR-4 Front approach still uses +X flanking front wall");
		Require(!IsInVehicleLaneExclusion(BuildingSurfaceKind::VehicleFactory, vf, res.standPos, false),
			"NEAR-4b Front approach stays strictly outside VF vehicle exit lane");
		Require(std::fabs(res.standPos.y) > kVfLaneHalfWidth,
			"NEAR-4c Flanking front stand spot is outside +/-240 HU ramp corridor");
	}

	// Rotated 90-deg building: local +X points world +Y, local +Y points world -X.
	{
		const BuildingObb rotRax = MakeBeBarracks(1000.0f, 2000.0f, 256.0f, 90.0f);
		StandSpotSelectionRequest req;
		req.obb = rotRax;
		req.kind = BuildingSurfaceKind::Barracks;
		// Approach from world East (+X = local -Y -> face 3).
		req.approachPos = { 1900.0f, 2050.0f, 256.0f };
		req.buildingBaseZ = 256.0f;
		const StandSpotSelectionResult res = SelectBestSurfaceStandSpot(req, probe);
		Require(res.found && res.face == 3, "NEAR-5 90-deg rotated barracks projects onto world-East (local -Y) wall");
		Require(std::fabs(res.standPos.x - (1000.0f + 378.0f + 32.0f)) < 5.0f &&
			std::fabs(res.standPos.y - 2050.0f) < 5.0f,
			"NEAR-5b rotated straight-to-nearest matches exact wall projection");
	}
}

void TestRainbowroadVfSameDirectionNeighborSeparation()
{
	const BuildingObb vf = MakeNfVf(0.0f, 0.0f, 256.0f, 0.0f);
	auto probe = [&](const SurfaceCandidate& c) { return FlatClearProbe(c, 256.0f); };
	const Point3D sameStart = { 0.0f, 1600.0f, 256.0f };

	// Engineer 1 takes exact straight-in point (0, 860).
	StandSpotSelectionRequest req1;
	req1.obb = vf;
	req1.kind = BuildingSurfaceKind::VehicleFactory;
	req1.approachPos = sameStart;
	req1.buildingBaseZ = 256.0f;
	req1.tieBreakParity = 0;
	const StandSpotSelectionResult r1 = SelectBestSurfaceStandSpot(req1, probe);
	Require(r1.found && r1.face == 1, "SPACE-1 first engineer takes facing +Y wall");

	// Engineer 2 approaches from the EXACT SAME direction (Rainbowroad NF-VF #211 regression):
	// MUST stay on the same facing wall and shift deterministically >= 96 HU away (never 11 HU).
	std::vector<Point3D> taken = { r1.standPos };
	StandSpotSelectionRequest req2 = req1;
	req2.teammateSpots = taken.data();
	req2.teammateCount = taken.size();
	req2.tieBreakParity = 1;
	const StandSpotSelectionResult r2 = SelectBestSurfaceStandSpot(req2, probe);
	Require(r2.found && r2.face == 1, "SPACE-2 second engineer stays on same facing wall without detouring around VF");
	const float sep12 = Dist2D(r1.standPos, r2.standPos);
	Require(sep12 >= kMinTeammateSpacing - 0.1f && sep12 <= 140.0f,
		"SPACE-2b second engineer separated cleanly to >= 96 HU neighbor section (no 11-HU stacking)");

	// Engineer 3 from the same direction shifts cleanly to the opposite neighbor slot >= 96 HU from both.
	taken.push_back(r2.standPos);
	StandSpotSelectionRequest req3 = req1;
	req3.teammateSpots = taken.data();
	req3.teammateCount = taken.size();
	req3.tieBreakParity = 0;
	const StandSpotSelectionResult r3 = SelectBestSurfaceStandSpot(req3, probe);
	Require(r3.found && r3.face == 1, "SPACE-3 third engineer also fans along facing wall");
	Require(Dist2D(r1.standPos, r3.standPos) >= kMinTeammateSpacing - 0.1f &&
		Dist2D(r2.standPos, r3.standPos) >= kMinTeammateSpacing - 0.1f,
		"SPACE-3b all three engineers stay mutually >= 96 HU apart");

	// Blocked sightline on nearest surface point (hitsBuilding == false due to teammate standing in ray):
	// shifts deterministically to the next unobstructed wall segment.
	auto blockedCenterProbe = [&](const SurfaceCandidate& c) {
		StandProbeResult r = FlatClearProbe(c, 256.0f);
		if (c.face == 1 && std::fabs(r.standPos.x) < 40.0f)
			r.hitsBuilding = false;
		return r;
	};
	const StandSpotSelectionResult rUnblocked = SelectBestSurfaceStandSpot(req1, blockedCenterProbe);
	Require(rUnblocked.found && rUnblocked.face == 1 && std::fabs(rUnblocked.standPos.x) >= 40.0f,
		"SPACE-4 blocked ray at nearest point shifts along perimeter to unobstructed wall segment");
}

void TestBeRaxElevationRejectionAndPadVehicleLane()
{
	// BE-Rax #195 regression: ground is z=256, but the facing +Y strut/roof edge sits at z=336 (+80 HU).
	// Even though the +Y edge is much closer to the engineer, +80 HU MUST be strictly rejected!
	const BuildingObb rax = MakeBeBarracks(0.0f, 0.0f, 256.0f, 0.0f);
	auto roofLedgeProbe = [&](const SurfaceCandidate& c) {
		const float z = (c.face == 1) ? 336.0f : 256.0f; // +80 HU ledge on +Y wall
		return FlatClearProbe(c, z);
	};
	StandSpotSelectionRequest req;
	req.obb = rax;
	req.kind = BuildingSurfaceKind::Barracks;
	req.approachPos = { 0.0f, 900.0f, 256.0f };
	req.buildingBaseZ = 256.0f;
	const StandSpotSelectionResult res = SelectBestSurfaceStandSpot(req, roofLedgeProbe);
	Require(res.found && res.face != 1, "ELEV-1 +80 HU roof/strut edge (z=336) is rejected");
	Require(std::fabs(res.standPos.z - 256.0f) < 1.0f, "ELEV-1b grounded stand spot at z=256 is chosen instead");

	// Steep sloped strut normal (< 0.72) is also rejected even at mild elevation.
	Require(!IsStandElevationValid(BuildingSurfaceKind::Barracks, 256.0f, 336.0f, 1.0f, false),
		"ELEV-2 +80 HU rise fails IsStandElevationValid");
	Require(!IsStandElevationValid(BuildingSurfaceKind::Barracks, 256.0f, 276.0f, 0.60f, false),
		"ELEV-3 steep sloped strut (normalZ=0.60) fails IsStandElevationValid");
	Require(IsStandElevationValid(BuildingSurfaceKind::Barracks, 256.0f, 286.0f, 0.92f, false),
		"ELEV-4 gentle terrain slope (+30 HU, normalZ=0.92) passes");
	// Etappe B3: Tall emp_eng_map_brush span (e.g. emp_slaughtered Bridge z=[640..824],
	// emp_mvalley dam_ramp z=[-4409..-4160], emp_isle bridge z=[-120..+296]) accepts
	// abutments along the full [minZ - 96, maxZ + 64] vertical span, while standard buildings
	// still reject +80 HU roof ledges regardless of buildingMaxZ.
	Require(IsStandElevationValidForSpan(BuildingSurfaceKind::MapObject, 640.0f, 824.0f, 824.0f, 1.0f, false),
		"ELEV-MAP-1 bridge top abutment at bmaxs.z (+184 HU above bmins.z) passes");
	Require(IsStandElevationValidForSpan(BuildingSurfaceKind::MapObject, -4409.0f, -4160.0f, -4160.0f, 1.0f, false),
		"ELEV-MAP-2 dam ramp top abutment (+249 HU above bmins.z) passes");
	Require(IsStandElevationValidForSpan(BuildingSurfaceKind::MapObject, -120.0f, 296.0f, 296.0f, 1.0f, false),
		"ELEV-MAP-3 emp_isle bridge abutment (+416 HU above bmins.z) passes");
	Require(IsStandElevationValidForSpan(BuildingSurfaceKind::MapObject, -4409.0f, -4160.0f, -4440.0f, 1.0f, false),
		"ELEV-MAP-4 dam ramp bottom stand spot (-31 HU below bmins.z) passes");
	Require(!IsStandElevationValidForSpan(BuildingSurfaceKind::MapObject, 640.0f, 824.0f, 920.0f, 1.0f, false),
		"ELEV-MAP-5 +96 HU above bridge top still fails");
	Require(!IsStandElevationValidForSpan(BuildingSurfaceKind::MapObject, 640.0f, 824.0f, 520.0f, 1.0f, false),
		"ELEV-MAP-6 -120 HU below bridge bottom still fails");
	Require(!IsStandElevationValidForSpan(BuildingSurfaceKind::Barracks, 256.0f, 476.0f, 336.0f, 1.0f, false),
		"ELEV-MAP-7 standard Barracks still rejects +80 HU roof even with maxZ=476");

	// SelectBestSurfaceStandSpot for tall bridge MapObject picks the abutment at bmaxs.z.
	{
		BuildingObb bridge;
		bridge.originX = 0.0f; bridge.originY = 0.0f; bridge.originZ = 732.0f;
		bridge.minX = -384.0f; bridge.maxX = 384.0f;
		bridge.minY = -1360.0f; bridge.maxY = 1360.0f;
		bridge.minZ = -92.0f; bridge.maxZ = 92.0f; // world Z [640..824]
		StandSpotSelectionRequest bridgeReq;
		bridgeReq.obb = bridge;
		bridgeReq.kind = BuildingSurfaceKind::MapObject;
		bridgeReq.approachPos = { 0.0f, -1800.0f, 824.0f };
		bridgeReq.buildingBaseZ = 640.0f;
		auto abutmentProbe = [&](const SurfaceCandidate& c) {
			return FlatClearProbe(c, 824.0f);
		};
		const StandSpotSelectionResult bridgeRes = SelectBestSurfaceStandSpot(bridgeReq, abutmentProbe);
		Require(bridgeRes.found && std::fabs(bridgeRes.standPos.z - 824.0f) < 1.0f,
			"ELEV-MAP-8 SelectBestSurfaceStandSpot accepts bridge abutment at z=824");
	}

	// Repair Pad with active vehicle in +/-Y drive-through: engineer avoids +/-Y ends and moves to +/-X flank.
	BuildingObb pad;
	pad.originZ = 256.0f;
	pad.minX = -495.0f; pad.maxX = 495.0f;
	pad.minY = -850.0f; pad.maxY = 850.0f;
	pad.minZ = 0.0f; pad.maxZ = 180.0f;
	StandSpotSelectionRequest padReq;
	padReq.obb = pad;
	padReq.kind = BuildingSurfaceKind::RepairPad;
	padReq.approachPos = { 0.0f, 1200.0f, 256.0f };
	padReq.buildingBaseZ = 256.0f;
	padReq.vehicleActiveInLane = true;
	auto flatProbe = [&](const SurfaceCandidate& c) { return FlatClearProbe(c, 256.0f); };
	const StandSpotSelectionResult padRes = SelectBestSurfaceStandSpot(padReq, flatProbe);
	Require(padRes.found && !IsInVehicleLaneExclusion(BuildingSurfaceKind::RepairPad, pad, padRes.standPos, true),
		"LANE-PAD-1 active vehicle on Repair Pad keeps engineer outside +/-Y drive-through corridor");
}

void TestFireProofContactAndSectorRotation()
{
	// 1. Active enemy fire while repairing: building takes net damage / stagnates,
	//    BUT kit hits building cleanly AND consumes clip -> MUST NOT mark spot broken!
	{
		RepairContactObservation underFire;
		underFire.healthIncreased = false;
		underFire.buildingTookDamage = true;
		underFire.currentRayHitsBuilding = true;
		underFire.firingFrames = 120;
		underFire.directHitFrames = 115;
		underFire.clipDropCount = 12;
		underFire.currentClip = 42;
		underFire.deadlineReached = true;
		underFire.elapsedNoGainSeconds = 12.0f;
		Require(EvaluateRepairContact(underFire) == RepairProgressVerdict::ActiveRepairUnderFire,
			"FIRE-1 hitting building + clip drop under enemy fire keeps covered spot (ActiveRepairUnderFire)");

		// Empty-clip steady regen spending under fire (clip pinned <= 2 while hitting building):
		RepairContactObservation emptyClipUnderFire = underFire;
		emptyClipUnderFire.clipDropCount = 0;
		emptyClipUnderFire.lowClipHitFrames = 60;
		emptyClipUnderFire.currentClip = 0;
		Require(EvaluateRepairContact(emptyClipUnderFire) == RepairProgressVerdict::ActiveRepairUnderFire,
			"FIRE-2 pinned low clip with solid building hit under enemy fire stays ActiveRepairUnderFire");
	}

	// 2. Truly ineffective beam (teammate blocking ray OR out of reach OR zero clip consumed):
	//    MUST report IneffectiveBeamStall -> triggers sector ban & guaranteed edge switch!
	{
		RepairContactObservation blockedByMate;
		blockedByMate.healthIncreased = false;
		blockedByMate.buildingTookDamage = true; // even if enemy shoots the building!
		blockedByMate.currentRayHitsBuilding = false;
		blockedByMate.firingFrames = 90;
		blockedByMate.directHitFrames = 0;
		blockedByMate.clipDropCount = 0;
		blockedByMate.currentClip = 100;
		blockedByMate.deadlineReached = false;
		blockedByMate.elapsedNoGainSeconds = 5.5f;
		Require(EvaluateRepairContact(blockedByMate) == RepairProgressVerdict::IneffectiveBeamStall,
			"STALL-1 teammate-blocked ray with 0 hits & 0 clip drop fast-fails as IneffectiveBeamStall");

		RepairContactObservation noDischarge;
		noDischarge.healthIncreased = false;
		noDischarge.currentRayHitsBuilding = true;
		noDischarge.firingFrames = 180;
		noDischarge.directHitFrames = 180;
		noDischarge.clipDropCount = 0;
		noDischarge.lowClipHitFrames = 0;
		noDischarge.currentClip = 100; // kit never discharged at all
		noDischarge.deadlineReached = true;
		noDischarge.elapsedNoGainSeconds = 12.0f;
		Require(EvaluateRepairContact(noDischarge) == RepairProgressVerdict::IneffectiveBeamStall,
			"STALL-2 deadline reached with 0 clip consumption triggers IneffectiveBeamStall");
	}

	// 3. Sector ban guarantees rotation onto a DIFFERENT OBB edge (Rainbowroad NF-VF #211 4x stall regression).
	{
		const BuildingObb vf = MakeNfVf(0.0f, 0.0f, 256.0f, 0.0f);
		auto flatProbe = [&](const SurfaceCandidate& c) { return FlatClearProbe(c, 256.0f); };

		StandSpotSelectionRequest req;
		req.obb = vf;
		req.kind = BuildingSurfaceKind::VehicleFactory;
		req.approachPos = { 0.0f, 1200.0f, 256.0f };
		req.buildingBaseZ = 256.0f;

		const StandSpotSelectionResult first = SelectBestSurfaceStandSpot(req, flatProbe);
		Require(first.found && first.face == 1, "ROT-1 initial stand spot is on +Y face");

		std::uint32_t bannedSectors = 0;
		std::uint8_t bannedFaces = 0;
		BanFailedSector(vf, first.standPos, bannedSectors, bannedFaces);
		Require((bannedFaces & (1u << 1)) != 0u, "ROT-2 failed +Y face is marked banned");

		req.bannedSectorMask = bannedSectors;
		req.bannedFaceMask = bannedFaces;
		const std::vector<Point3D> bad = { first.standPos };
		req.badSpots = bad.data();
		req.badSpotCount = bad.size();

		const StandSpotSelectionResult second = SelectBestSurfaceStandSpot(req, flatProbe);
		Require(second.found && second.face != first.face,
			"ROT-3 next attempt after ineffective-beam stall rotates onto a DIFFERENT OBB edge");
		Require(Dist2D(first.standPos, second.standPos) > 250.0f,
			"ROT-3b rotated stand spot is well clear of the dead spot");

		// Ban second face too -> rotates cleanly onto a third distinct OBB edge!
		BanFailedSector(vf, second.standPos, bannedSectors, bannedFaces);
		req.bannedSectorMask = bannedSectors;
		req.bannedFaceMask = bannedFaces;
		const StandSpotSelectionResult third = SelectBestSurfaceStandSpot(req, flatProbe);
		Require(third.found && third.face != first.face && third.face != second.face,
			"ROT-4 banning second edge rotates onto a third distinct OBB edge");
	}
}

void TestBarracksUnderFireInteriorShelterAndEgress()
{
	// Full-size NF Barracks at origin, yaw=0 (doors at +/-X = +/-496, baffle at +/-232, y=[-93..+131]).
	BuildingObb nfRax;
	nfRax.originX = 0.0f;
	nfRax.originY = 0.0f;
	nfRax.originZ = 256.0f;
	nfRax.yawDeg = 0.0f;
	nfRax.minX = -496.0f; nfRax.maxX = 496.0f;
	nfRax.minY = -360.0f; nfRax.maxY = 360.0f;
	nfRax.minZ = 0.0f; nfRax.maxZ = 220.0f;

	const EmpiresBuildingExit::BarracksObb exitObb = ToBarracksExitObb(nfRax, 2, 123);

	// Enemy shooting from North-East (1200, 900, 256) while Engineer is on exposed East/North exterior.
	ShelterResolutionRequest req;
	req.obb = nfRax;
	req.kind = BuildingSurfaceKind::Barracks;
	req.botTeam = 2;
	req.buildingTeam = 2;
	req.buildingEntIndex = 123;
	req.buildingFullyBuilt = true;
	req.buildingBaseZ = 256.0f;
	req.approachPos = { 420.0f, 390.0f, 256.0f };
	req.threatPos = { 1200.0f, 900.0f, 256.0f };

	auto doorAnchorProbe = [&](float ax, float ay, float refZ) {
		EmpiresBuildingExit::BarracksEgressAnchorProbe ap;
		ap.groundHit = true;
		ap.groundZ = refZ;
		ap.normalZ = 1.0f;
		ap.standClear = true;
		ap.hasNavMesh = true;
		ap.navAnchor = { ax, ay, refZ };
		ap.navCanReachGoal = true;
		return ap;
	};
	auto clearHullLeg = [](float, float, float, float, float, float) { return true; };
	auto interiorSpotProbe = [&](const Point3D& pt) {
		InteriorSpotProbe sp;
		sp.groundValid = true;
		sp.floorZ = 256.0f;
		sp.hullClear = true;
		// Spots tucked behind the baffle (|x| <= 200 or |y| >= 130) are shielded from NE doorway fire.
		sp.shieldedFromThreat = (std::fabs(pt.x) <= 200.0f) || (std::fabs(pt.y) >= 130.0f);
		// Verify interior aim contract via SelectBestInteriorAimRay:
		// probe 0 points out the open doorway (hitsBuilding == false -> MUST be rejected),
		// probe 1 hits a solid interior wall/baffle at 44 HU (hitsBuilding == true -> chosen!).
		const InteriorAimRayProbe aimProbes[3] = {
			{ false, false, 120.0f, { pt.x + 100.0f, pt.y, 300.0f } }, // open doorway air -> reject!
			{ true,  true,   52.0f, { pt.x, pt.y, 256.0f } },          // floor hit -> lower priority
			{ true,  false,  44.0f, { pt.x, pt.y + 44.0f, 304.0f } },  // solid interior baffle/wall -> pick!
		};
		sp.hasSolidInteriorAim = SelectBestInteriorAimRay(aimProbes, 3, sp.interiorAimPos);
		return sp;
	};
	auto leewardProbe = [&](const SurfaceCandidate& c) {
		LeewardProbeResult lr;
		lr.stand = FlatClearProbe(c, 256.0f);
		lr.shieldedFromThreat = (c.face == 2 || c.face == 3);
		return lr;
	};

	const ShelterResolutionResult res = ResolveBuildingCoverShelter(
		req, doorAnchorProbe, clearHullLeg, interiorSpotProbe, leewardProbe);
	Require(res.found && res.kind == CoverShelterKind::BarracksInterior,
		"COVER-RAX-1 built friendly barracks under NE fire resolves to BarracksInterior shelter");
	Require(!EmpiresBuildingExit::IsPointInsideBarracksObb(exitObb, res.doorAnchor.x, res.doorAnchor.y, res.doorAnchor.z, 0.0f),
		"COVER-RAX-2 external doorway anchor lies strictly outside barracks OBB for A* NavMesh routing");
	Require(EmpiresBuildingExit::IsPointInsideBarracksObb(exitObb, res.shelterSpot.x, res.shelterSpot.y, res.shelterSpot.z, 0.0f),
		"COVER-RAX-3 verified interior shelter spot lies inside barracks behind doorway baffle");
	Require(res.interiorWaypointCount >= 2 && res.shieldedFromThreat,
		"COVER-RAX-4 interior shelter has verified multi-leg path and threat shielding");
	Require(std::fabs(res.shelterAim.z - 304.0f) < 1.0f,
		"COVER-RAX-5 interior aim picks solid interior wall/baffle instead of open doorway air or floor");

	// After repair finishes inside the barracks, Etappe A2's normal doorway egress cleanly exits!
	const EmpiresBuildingExit::BarracksEgressResult egress =
		EmpiresBuildingExit::SelectBestBarracksEgress(
			exitObb, res.shelterSpot.x, res.shelterSpot.y, res.shelterSpot.z,
			true, -1200.0f, 0.0f, doorAnchorProbe, clearHullLeg);
	Require(egress.found &&
		!EmpiresBuildingExit::IsPointInsideBarracksObb(
			exitObb, egress.externalAnchor.x, egress.externalAnchor.y, egress.externalAnchor.z, 0.0f),
		"COVER-RAX-6 normal Etappe A2 barracks egress cleanly guides engineer back outside after completion");

	// All barracks doors blocked -> cleanly falls back to Tier B LeewardExterior backside!
	auto blockedDoors = [](float, float, float, float, float, float) { return false; };
	const ShelterResolutionResult fallback = ResolveBuildingCoverShelter(
		req, doorAnchorProbe, blockedDoors, interiorSpotProbe, leewardProbe);
	Require(fallback.found && fallback.kind == CoverShelterKind::LeewardExterior &&
		(fallback.leewardFace == 2 || fallback.leewardFace == 3),
		"COVER-RAX-7 blocked barracks doors fall back to shielded LeewardExterior backside");

	// Unfinished barracks (ghost/frame, !buildingFullyBuilt) -> skips interior, uses LeewardExterior!
	ShelterResolutionRequest unfinishedReq = req;
	unfinishedReq.buildingFullyBuilt = false;
	const ShelterResolutionResult unfinishedRes = ResolveBuildingCoverShelter(
		unfinishedReq, doorAnchorProbe, clearHullLeg, interiorSpotProbe, leewardProbe);
	Require(unfinishedRes.found && unfinishedRes.kind == CoverShelterKind::LeewardExterior,
		"COVER-RAX-8 unfinished barracks never enters non-walkable interior; uses LeewardExterior");
}

void TestVfAndRefineryUnderFireLeewardBackside()
{
	auto unusedDoor = [](float, float, float) { return EmpiresBuildingExit::BarracksEgressAnchorProbe{}; };
	auto unusedLeg = [](float, float, float, float, float, float) { return false; };
	auto unusedInterior = [](const Point3D&) { return InteriorSpotProbe{}; };

	// 1. Vehicle Factory under fire from West (-X, behind VF):
	//    Leeward side is East (+X), BUT the VF spawn/exit hall & front ramp corridor
	//    (|localY| <= 240..280 HU on +X) MUST be strictly excluded!
	{
		const BuildingObb vf = MakeNfVf(0.0f, 0.0f, 256.0f, 0.0f);
		ShelterResolutionRequest req;
		req.obb = vf;
		req.kind = BuildingSurfaceKind::VehicleFactory;
		req.botTeam = 2;
		req.buildingTeam = 2;
		req.buildingFullyBuilt = true;
		req.buildingBaseZ = 256.0f;
		req.approachPos = { -450.0f, 50.0f, 256.0f };
		req.threatPos = { -1800.0f, 0.0f, 256.0f };
		req.vehicleActiveInLane = true;

		auto vfLeewardProbe = [&](const SurfaceCandidate& c) {
			LeewardProbeResult lr;
			lr.stand = FlatClearProbe(c, 256.0f);
			// East (+X, face 0) is fully shielded behind the VF from a West (-X) shooter.
			lr.shieldedFromThreat = (c.face == 0);
			return lr;
		};

		const ShelterResolutionResult res = ResolveBuildingCoverShelter(
			req, unusedDoor, unusedLeg, unusedInterior, vfLeewardProbe);
		Require(res.found && res.kind == CoverShelterKind::LeewardExterior,
			"COVER-VF-1 VF under West fire resolves to LeewardExterior (never interior)");
		Require(res.leewardFace == 0 && res.shieldedFromThreat,
			"COVER-VF-2 VF picks shielded East (+X) leeward side");
		Require(!IsInsideBuildingFootprint(vf, res.shelterSpot, 16.0f) &&
			!IsInVehicleLaneExclusion(BuildingSurfaceKind::VehicleFactory, vf, res.shelterSpot, true),
			"COVER-VF-3 VF leeward shelter is strictly outside vehicle spawn hall AND exit lane");
		Require(std::fabs(res.shelterSpot.y) > kVfLaneActiveHalfWidth,
			"COVER-VF-4 VF flanking leeward spot stays well clear of active +/-280 HU vehicle ramp");
	}

	// 2. Vehicle Factory under North (+Y) fire with 2 Engineers:
	//    Both sprint to South (-Y) leeward backside AND stay >= 96 HU separated!
	{
		const BuildingObb vf = MakeNfVf(0.0f, 0.0f, 256.0f, 0.0f);
		ShelterResolutionRequest req;
		req.obb = vf;
		req.kind = BuildingSurfaceKind::VehicleFactory;
		req.botTeam = 2;
		req.buildingTeam = 2;
		req.buildingFullyBuilt = true;
		req.buildingBaseZ = 256.0f;
		req.approachPos = { 0.0f, 860.0f, 256.0f };
		req.threatPos = { 0.0f, 2200.0f, 256.0f };

		auto southShieldProbe = [&](const SurfaceCandidate& c) {
			LeewardProbeResult lr;
			lr.stand = FlatClearProbe(c, 256.0f);
			lr.shieldedFromThreat = (c.face == 3); // South (-Y) wall shielded from North (+Y) fire
			return lr;
		};

		const ShelterResolutionResult e1 = ResolveBuildingCoverShelter(
			req, unusedDoor, unusedLeg, unusedInterior, southShieldProbe);
		Require(e1.found && e1.kind == CoverShelterKind::LeewardExterior && e1.leewardFace == 3,
			"COVER-VF-5 VF under North fire moves Engineer 1 to South (-Y) leeward backside");

		const Point3D taken[1] = { e1.shelterSpot };
		req.teammateSpots = taken;
		req.teammateCount = 1;
		req.tieBreakParity = 1;
		const ShelterResolutionResult e2 = ResolveBuildingCoverShelter(
			req, unusedDoor, unusedLeg, unusedInterior, southShieldProbe);
		Require(e2.found && e2.leewardFace == 3 && Dist2D(e1.shelterSpot, e2.shelterSpot) >= kMinTeammateSpacing - 0.1f,
			"COVER-VF-6 second Engineer on VF leeward backside stays >= 96 HU separated");
	}

	// 3. Solid Refinery under North-East fire -> moves to South/West leeward backside!
	{
		BuildingObb ref;
		ref.originZ = 256.0f;
		ref.minX = -207.0f; ref.maxX = 162.0f;
		ref.minY = -247.0f; ref.maxY = 220.0f;
		ref.minZ = 0.0f; ref.maxZ = 240.0f;

		ShelterResolutionRequest req;
		req.obb = ref;
		req.kind = BuildingSurfaceKind::Standard;
		req.botTeam = 2;
		req.buildingTeam = 2;
		req.buildingFullyBuilt = true;
		req.buildingBaseZ = 256.0f;
		req.approachPos = { 194.0f, 0.0f, 256.0f };
		req.threatPos = { 1400.0f, 1200.0f, 256.0f };

		auto refProbe = [&](const SurfaceCandidate& c) {
			LeewardProbeResult lr;
			lr.stand = FlatClearProbe(c, 256.0f);
			lr.shieldedFromThreat = (c.face == 2 || c.face == 3); // -X and -Y shielded from NE
			return lr;
		};
		const ShelterResolutionResult res = ResolveBuildingCoverShelter(
			req, unusedDoor, unusedLeg, unusedInterior, refProbe);
		Require(res.found && res.kind == CoverShelterKind::LeewardExterior &&
			(res.leewardFace == 2 || res.leewardFace == 3) && res.shieldedFromThreat,
			"COVER-REF-1 Refinery under NE fire sprints to shielded SW leeward backside");
	}

	// 4. Cover trigger & hysteresis policy checks.
	{
		CoverTriggerInput exposed;
		exposed.alive = true;
		exposed.health = 80;
		exposed.buildingAssigned = true;
		exposed.distToBuilding2D = 120.0f;
		exposed.tookRecentDamage = true;
		exposed.directEnemyLos = true;
		exposed.hasThreatOrigin = true;
		exposed.threatDist2D = 900.0f;
		exposed.hasReachableShelter = true;
		const CoverTriggerDecision d1 = EvaluateBuildingCoverTrigger(exposed);
		Require(d1.triggerRelocation && d1.suppressGenericCover,
			"TRIG-1 exposed engineer near building with shelter triggers cover sprint & suppresses generic COVER");

		CoverTriggerInput shielded = exposed;
		shielded.directEnemyLos = false;
		shielded.currentlyShielded = true;
		const CoverTriggerDecision d2 = EvaluateBuildingCoverTrigger(shielded);
		Require(!d2.triggerRelocation && d2.suppressGenericCover,
			"TRIG-2 already shielded engineer stays in shelter & suppresses generic COVER");

		CoverTriggerInput criticalNoCover = exposed;
		criticalNoCover.health = 18;
		criticalNoCover.hasReachableShelter = false;
		const CoverTriggerDecision d3 = EvaluateBuildingCoverTrigger(criticalNoCover);
		Require(!d3.triggerRelocation && !d3.suppressGenericCover,
			"TRIG-3 critically low HP without reachable shelter yields to generic survival COVER");
	}

	// 5. Leave the work only for a shelter that is elsewhere and better (Palmbay 20261227-213846).
	{
		ShelterRelocationInput first;
		first.shelterShielded = true;
		first.shelterDist2D = 300.0f;
		Require(ShouldRelocateToShelter(first), "RELOC-1 exposed engineer runs to a shielded spot");
		first.shelterDist2D = 58.0f;
		Require(ShouldRelocateToShelter(first), "RELOC-2 first shelter: short step to a shielded spot");
		first.shelterDist2D = 11.0f;
		Require(!ShouldRelocateToShelter(first), "RELOC-3 already on the chosen spot keeps building");
		first.shelterShielded = false;
		first.shelterDist2D = 58.0f;
		Require(!ShouldRelocateToShelter(first), "RELOC-4 no short step to an unverified spot");
		first.shelterDist2D = 300.0f;
		Require(ShouldRelocateToShelter(first), "RELOC-5 geometric backside still used for the first run");

		// userid=2 at (-2430 5601), chosen (-2374 5586), (-2430 5590), (-2454 5590).
		ShelterRelocationInput settled;
		settled.settled = true;
		settled.shelterShielded = true;
		for (const float dist : { 58.0f, 11.0f, 26.4f })
		{
			settled.shelterDist2D = dist;
			settled.hurt = false;
			Require(!ShouldRelocateToShelter(settled), "RELOC-6 settled engineer ignores the same place");
			settled.hurt = true;
			Require(!ShouldRelocateToShelter(settled), "RELOC-7 same place is no better when hit");
		}
		settled.shelterDist2D = 250.0f;
		settled.hurt = false;
		settled.holdActive = true;
		Require(ShouldHoldShelter(settled) && !ShouldRelocateToShelter(settled),
			"RELOC-8 seeing the enemy does not break the hold time");
		settled.hurt = true;
		Require(!ShouldHoldShelter(settled) && ShouldRelocateToShelter(settled),
			"RELOC-9 a hit moves to another shielded spot at once");
		settled.hurt = false;
		settled.holdActive = false;
		Require(ShouldRelocateToShelter(settled), "RELOC-10 after the hold another shielded spot is used");
		settled.shelterShielded = false;
		Require(!ShouldRelocateToShelter(settled), "RELOC-11 settled engineer never leaves for an open spot");

		Require(!HasArrivedAtShelter(65.0f, false, 0.5f), "ARRIVE-1 exposed 65 HU short walks on");
		Require(HasArrivedAtShelter(65.0f, true, 0.5f), "ARRIVE-2 shielded within the radius is enough");
		Require(HasArrivedAtShelter(20.0f, false, 0.5f), "ARRIVE-3 on the spot");
		Require(HasArrivedAtShelter(65.0f, false, 4.0f), "ARRIVE-4 blocked spot is accepted after 4 s");
		Require(!HasArrivedAtShelter(90.0f, true, 9.0f), "ARRIVE-5 outside the radius never arrives");
	}
}

void TestNearbyUnbuiltBuildingAssist()
{
	// Free engineer <= 1000 HU from an unfinished friendly building assists immediately.
	Require(ShouldAssistNearbyUnbuiltBuilding(true, false, false, false, 20, 400, 650.0f, 40.0f, 0, false),
		"UNBUILT-1 free engineer <= 1000 HU assists unfinished barracks");
	Require(ShouldAssistNearbyUnbuiltBuilding(true, false, false, false, 20, 400, 990.0f, 120.0f, 2, false),
		"UNBUILT-2 up to 3 builders allowed on major unfinished building");
	Require(!ShouldAssistNearbyUnbuiltBuilding(true, false, false, false, 20, 400, 650.0f, 40.0f, 3, false),
		"UNBUILT-3 major building builder cap (3) respected");
	Require(!ShouldAssistNearbyUnbuiltBuilding(true, false, false, false, 20, 200, 400.0f, 20.0f, 2, true),
		"UNBUILT-4 minor turret builder cap (2) respected");
	Require(!ShouldAssistNearbyUnbuiltBuilding(true, false, false, true, 200, 400, 300.0f, 0.0f, 0, false),
		"UNBUILT-5 finished damaged building is NOT treated as unbuilt-assist");
	Require(!ShouldAssistNearbyUnbuiltBuilding(true, false, false, false, 20, 400, 1250.0f, 0.0f, 0, false),
		"UNBUILT-6 beyond 1000 HU is ignored");
	Require(!ShouldAssistNearbyUnbuiltBuilding(true, false, false, false, 20, 400, 500.0f, 320.0f, 0, false),
		"UNBUILT-7 different floor (> 260 HU dz) is ignored");
	Require(!ShouldAssistNearbyUnbuiltBuilding(true, true, false, false, 20, 400, 200.0f, 0.0f, 0, false),
		"UNBUILT-8 busy/higher-duty engineer is never interrupted");
	Require(!ShouldAssistNearbyUnbuiltBuilding(true, false, true, false, 20, 400, 200.0f, 0.0f, 0, false),
		"UNBUILT-9 engineer in active combat does not stop fighting to weld");
}
} // namespace

int main()
{
	TestStraightToNearestFromAllDirections();
	TestRainbowroadVfSameDirectionNeighborSeparation();
	TestBeRaxElevationRejectionAndPadVehicleLane();
	TestFireProofContactAndSectorRotation();
	TestBarracksUnderFireInteriorShelterAndEgress();
	TestVfAndRefineryUnderFireLeewardBackside();
	TestNearbyUnbuiltBuildingAssist();
	std::cout << "PASS engineer surface contract\n";
	return 0;
}
