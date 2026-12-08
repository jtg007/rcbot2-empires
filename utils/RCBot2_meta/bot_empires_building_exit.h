#ifndef RCBOT_EMPIRES_BUILDING_EXIT_H
#define RCBOT_EMPIRES_BUILDING_EXIT_H

// Shared, engine-free building exit & doorway contract for Empires directed base buildings
// (Vehicle Factory, Barracks, Repair Pad).
//
// Verified local building axes from Empires MDLs/PHYs (models_legacy_dir.vpk):
//   - Vehicle Factory (type 5): single vehicle exit along local +X (buildingYaw).
//       NF nf_vehiclefactory.mdl: ramp +517.5, OBB [-414..+920] x [-828..+828].
//       BE imp_vehiclefactory.mdl: ramp +750.0, OBB [-748..+1200] x [-552..+677].
//   - Repair Pad (type 4): symmetric drive-through along local +/-Y (buildingYaw +/- 90 deg).
//       NF nf_repairpad.mdl:  OBB [-495..+495] x [-850..+850].
//       BE imp_repairpad.mdl: OBB [-540..+591] x [-900..+900].
//   - Barracks (type 1): infantry doorways.
//       NF nf_barracks.mdl/.phy:  open doorways on local +/-X, solid walls on +/-Y;
//                                 OBB [-496..+496] x [-357..+357], floor slab top z=+15.9.
//       BE imp_barracks.mdl/.phy: primary doorways on local +/-X, side doorways on local +/-Y;
//                                 OBB [-560..+560] x [-378..+378], floor slab top z=+28.0.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace EmpiresBuildingExit
{
constexpr float kDegToRad = 0.017453292519943295f;
constexpr float kRadToDeg = 57.29577951308232f;

enum class BuildingKind
{
	None = 0,
	VehicleFactory,
	Barracks,
	RepairPad
};

inline BuildingKind BuildingKindForBuildType(int buildType)
{
	switch (buildType)
	{
	case 1: return BuildingKind::Barracks;
	case 4: return BuildingKind::RepairPad;
	case 5: return BuildingKind::VehicleFactory;
	default: return BuildingKind::None;
	}
}

inline bool IsDirectedBuildingType(int buildType)
{
	return BuildingKindForBuildType(buildType) != BuildingKind::None;
}

inline float NormalizeAngleDeg(float deg)
{
	if (!std::isfinite(deg))
		return 0.0f;
	while (deg > 180.0f)
		deg -= 360.0f;
	while (deg <= -180.0f)
		deg += 360.0f;
	return deg;
}

struct ExitDirectionSpec
{
	float localYawOffsetDeg = 0.0f;  // Offset from buildingYaw to world exit direction
	float footprintEdgeDist = 0.0f;  // Distance from building center to outer ramp/door edge along axis
	float runoutDist = 0.0f;         // Required clear runout distance from center (ramp + vehicle/infantry clearance)
	bool required = false;           // If true, this specific direction must reach full runoutDist
};

struct BuildingExitSpec
{
	bool valid = false;
	BuildingKind kind = BuildingKind::None;
	bool forVehicle = false;
	float preferredBuildingYawOffsetDeg = 0.0f; // buildingYaw = frontYaw + this + turn

	int exitCount = 0;
	ExitDirectionSpec exits[4]{};
	int requiredClearExits = 1;           // Minimum exits that must reach full runoutDist
	bool requireFootprintOnAllExits = false; // Every exit end must at least clear its own footprintEdgeDist

	float laneHalfWidth = 32.0f;
	float hullBottomZ = 18.0f;
	float hullTopZ = 88.0f;
	float sweepStartDist = 140.0f;
	float groundStartDist = 250.0f;
	float groundSampleStep = 200.0f;

	float maxStepDrop = 80.0f;
	float maxStepRise = 48.0f;
	float maxTotalDrop = 140.0f;
	float maxTotalRise = 96.0f;
	float minGroundNormalZ = 0.72f;
	float waterCheckHeight = 24.0f;

	int turnCount = 0;
	float turns[8]{};
};

// team: 2 = NF, 3 = BE (Imp); unknown team uses the conservative (larger) faction dimensions.
inline BuildingExitSpec SpecForDirectedBuilding(int buildType, int team)
{
	const bool nf = (team == 2);
	const bool be = (team == 3);
	BuildingExitSpec spec;
	switch (buildType)
	{
	case 5: // Vehicle Factory: local +X ramp + vehicle exit clearance
		spec.valid = true;
		spec.kind = BuildingKind::VehicleFactory;
		spec.forVehicle = true;
		spec.preferredBuildingYawOffsetDeg = 0.0f;
		spec.exitCount = 1;
		// NF ramp ends at 920 (+230 tank runout = 1150); BE ramp ends at 1200 (+100 runout = 1300).
		// Covers real ramp + spawned chassis length (e.g. Crossroads BE-VF #584 rock at 845..981 HU).
		spec.exits[0] = { 0.0f, nf ? 920.0f : 1200.0f, nf ? 1150.0f : 1300.0f, true };
		spec.requiredClearExits = 1;
		spec.requireFootprintOnAllExits = true;
		spec.laneHalfWidth = 90.0f;
		spec.hullBottomZ = 28.0f;
		spec.hullTopZ = 116.0f;
		spec.sweepStartDist = 180.0f;
		spec.groundStartDist = 350.0f;
		spec.groundSampleStep = 225.0f;
		spec.maxStepDrop = 96.0f;
		spec.maxStepRise = 64.0f;
		spec.maxTotalDrop = 180.0f;
		spec.maxTotalRise = 120.0f;
		spec.minGroundNormalZ = 0.80f;
		spec.waterCheckHeight = 32.0f;
		spec.turnCount = 8;
		spec.turns[0] = 0.0f;
		spec.turns[1] = 45.0f;
		spec.turns[2] = -45.0f;
		spec.turns[3] = 90.0f;
		spec.turns[4] = -90.0f;
		spec.turns[5] = 135.0f;
		spec.turns[6] = -135.0f;
		spec.turns[7] = 180.0f;
		return spec;

	case 4: // Repair Pad: symmetric drive-through along local +/-Y
		spec.valid = true;
		spec.kind = BuildingKind::RepairPad;
		spec.forVehicle = true;
		// Local +Y is buildingYaw + 90 -> buildingYaw = frontYaw - 90 aligns drive-through with frontYaw.
		spec.preferredBuildingYawOffsetDeg = -90.0f;
		spec.exitCount = 2;
		spec.exits[0] = { 90.0f, nf ? 850.0f : 900.0f, nf ? 1100.0f : 1150.0f, false };
		spec.exits[1] = { -90.0f, nf ? 850.0f : 900.0f, nf ? 1100.0f : 1150.0f, false };
		// Both ends must clear the pad's own ramp footprint (no ramp into rock/cliff), and at least
		// one end must have full drive-in/out runout (2/2 full drive-through is strictly preferred).
		spec.requiredClearExits = 1;
		spec.requireFootprintOnAllExits = true;
		spec.laneHalfWidth = 75.0f;
		spec.hullBottomZ = 28.0f;
		spec.hullTopZ = 108.0f;
		spec.sweepStartDist = 180.0f;
		spec.groundStartDist = 350.0f;
		spec.groundSampleStep = 225.0f;
		spec.maxStepDrop = 96.0f;
		spec.maxStepRise = 64.0f;
		spec.maxTotalDrop = 180.0f;
		spec.maxTotalRise = 120.0f;
		spec.minGroundNormalZ = 0.80f;
		spec.waterCheckHeight = 32.0f;
		spec.turnCount = 6;
		spec.turns[0] = 0.0f;
		spec.turns[1] = 30.0f;
		spec.turns[2] = -30.0f;
		spec.turns[3] = 60.0f;
		spec.turns[4] = -60.0f;
		spec.turns[5] = 90.0f;
		return spec;

	case 1: // Barracks: infantry doorways (NF +/-X; BE +/-X primary + +/-Y side corridors)
		spec.valid = true;
		spec.kind = BuildingKind::Barracks;
		spec.forVehicle = false;
		spec.preferredBuildingYawOffsetDeg = 0.0f;
		if (be)
		{
			spec.exitCount = 4;
			spec.exits[0] = { 0.0f, 560.0f, 680.0f, false };
			spec.exits[1] = { 180.0f, 560.0f, 680.0f, false };
			spec.exits[2] = { 90.0f, 378.0f, 500.0f, false };
			spec.exits[3] = { -90.0f, 378.0f, 500.0f, false };
		}
		else
		{
			spec.exitCount = 2;
			spec.exits[0] = { 0.0f, 496.0f, 620.0f, false };
			spec.exits[1] = { 180.0f, 496.0f, 620.0f, false };
		}
		spec.requiredClearExits = 1;
		spec.requireFootprintOnAllExits = false;
		spec.laneHalfWidth = 32.0f;
		spec.hullBottomZ = 18.0f;
		spec.hullTopZ = 88.0f;
		spec.sweepStartDist = 140.0f;
		spec.groundStartDist = 250.0f;
		spec.groundSampleStep = 175.0f;
		spec.maxStepDrop = 80.0f;
		spec.maxStepRise = 48.0f;
		spec.maxTotalDrop = 140.0f;
		spec.maxTotalRise = 96.0f;
		spec.minGroundNormalZ = 0.72f;
		spec.waterCheckHeight = 24.0f;
		spec.turnCount = 8;
		spec.turns[0] = 0.0f;
		spec.turns[1] = 45.0f;
		spec.turns[2] = -45.0f;
		spec.turns[3] = 90.0f;
		spec.turns[4] = -90.0f;
		spec.turns[5] = 135.0f;
		spec.turns[6] = -135.0f;
		spec.turns[7] = 180.0f;
		return spec;

	default:
		return spec;
	}
}

// Pure trace-filter decision shared by live Source Engine CExitLaneTraceFilter and offline tests:
// - HITS world geometry, prop_static, prop_dynamic, solid buildings, engineer walls, built map objects,
//   and (for vehicles) func_vehicleclip / vehicle physboxes.
// - IGNORES players / infantry bots, small/transient props (emp_eng_crate, prop_physics_multiplayer),
//   restrict volumes, non-solid triggers, unbuilt map holograms, and transient vehicles.
inline bool ShouldHitExitObstacle(bool isWorld, bool isClientPlayer, const char* className,
	bool isSolid, bool isTriggerOrNotSolid, bool forVehicle, bool isBuiltMapObject = true)
{
	if (isWorld)
		return true;
	if (!isSolid || isTriggerOrNotSolid)
		return false;
	if (isClientPlayer)
		return false;
	if (className == nullptr || className[0] == '\0')
		return true;
	if (std::strcmp(className, "player") == 0)
		return false;
	if (std::strcmp(className, "emp_eng_crate") == 0 ||
		std::strcmp(className, "prop_physics_multiplayer") == 0 ||
		std::strcmp(className, "prop_physics") == 0 ||
		std::strcmp(className, "emp_ammo_box") == 0 ||
		std::strcmp(className, "emp_eng_restrict") == 0 ||
		std::strcmp(className, "emp_comm_restrict") == 0 ||
		std::strcmp(className, "emp_resource_point") == 0)
		return false;
	if (std::strcmp(className, "emp_vehicle") == 0 ||
		std::strcmp(className, "emp_nf_commander") == 0 ||
		std::strcmp(className, "emp_imp_commander") == 0)
		return false;
	if (std::strcmp(className, "func_vehicleclip") == 0 ||
		std::strcmp(className, "emp_building_vehicle_physbox") == 0)
		return forVehicle;
	if (std::strcmp(className, "emp_eng_map_brush") == 0 ||
		std::strcmp(className, "emp_eng_map_model") == 0)
		return isBuiltMapObject;
	return true;
}

// Compute the axis-aligned XY box half-extent whose swept corridor perpendicular to (dirX, dirY)
// has exact half-width laneHalfWidth at every heading (compensating for the 45 deg diagonal factor).
inline float CorridorHalfExtentForAxisAlignedBox(float laneHalfWidth, float dirX, float dirY)
{
	const float denom = std::fabs(dirX) + std::fabs(dirY);
	return laneHalfWidth / (denom > 0.5f ? denom : 1.0f);
}

// Map-independent FrontYaw fallback contract:
//   1. Navmesh vehicle field or vehicle route direction (if available)
//   2. Direction toward known enemy CV / enemy base (if > 100 HU away)
//   3. Direction toward map center (if > 100 HU away)
//   4. None (returns false)
// Never uses map-name special cases.
inline bool ResolveFrontYawFallback(float atX, float atY,
	bool hasNavDir, float navYawDeg, const char* navSource,
	bool hasEnemyBase, float enemyX, float enemyY,
	bool hasMapCenter, float mapCenterX, float mapCenterY,
	float& outYawDeg, const char*& outSource)
{
	if (hasNavDir && std::isfinite(navYawDeg))
	{
		outYawDeg = NormalizeAngleDeg(navYawDeg);
		outSource = navSource != nullptr ? navSource : "nav";
		return true;
	}
	if (hasEnemyBase && std::isfinite(enemyX) && std::isfinite(enemyY))
	{
		const float dx = enemyX - atX;
		const float dy = enemyY - atY;
		if (dx * dx + dy * dy > 100.0f * 100.0f)
		{
			outYawDeg = NormalizeAngleDeg(std::atan2(dy, dx) * kRadToDeg);
			outSource = "enemy-cv";
			return true;
		}
	}
	if (hasMapCenter && std::isfinite(mapCenterX) && std::isfinite(mapCenterY))
	{
		const float dx = mapCenterX - atX;
		const float dy = mapCenterY - atY;
		if (dx * dx + dy * dy > 100.0f * 100.0f)
		{
			outYawDeg = NormalizeAngleDeg(std::atan2(dy, dx) * kRadToDeg);
			outSource = "map-center";
			return true;
		}
	}
	outSource = "none";
	return false;
}

enum class ExitRejectReason
{
	Clear = 0,
	InvalidSpec,
	NoGroundOrVoid,
	WaterBlocked,
	SlopeTooSteep,
	CliffDrop,
	ObstacleBlocked
};

inline const char* Name(ExitRejectReason reason)
{
	switch (reason)
	{
	case ExitRejectReason::Clear: return "clear";
	case ExitRejectReason::InvalidSpec: return "invalid-spec";
	case ExitRejectReason::NoGroundOrVoid: return "no-ground";
	case ExitRejectReason::WaterBlocked: return "water";
	case ExitRejectReason::SlopeTooSteep: return "steep-slope";
	case ExitRejectReason::CliffDrop: return "cliff-drop";
	case ExitRejectReason::ObstacleBlocked: return "obstacle";
	}
	return "unknown";
}

struct GroundSampleResult
{
	bool hit = false;
	bool startSolid = false;
	bool hitSky = false;
	bool inWater = false;
	float groundZ = 0.0f;
	float normalZ = 0.0f;
};

struct HullSweepResult
{
	bool startSolid = false;
	float fraction = 1.0f;
	const char* blockerClass = nullptr;
};

struct ExitDirectionEval
{
	bool clear = false;
	bool footprintClear = false;
	float clearDistance = 0.0f;
	ExitRejectReason reason = ExitRejectReason::Clear;
	const char* blockerClass = nullptr;
};

struct ExitYawSelection
{
	bool hasClearYaw = false;
	bool allExitsClear = false;
	bool frontExitClear = false;
	int clearExits = 0;
	int totalExits = 0;
	float chosenYawDeg = 0.0f;
	float chosenTurnDeg = 0.0f;
	float minClearDistance = 0.0f;
	ExitRejectReason rejectReason = ExitRejectReason::Clear;
	const char* firstBlockerClass = nullptr;
};

// Evaluates a single world exit direction from (originX, originY, originZ) using ground-following
// segmented hull sweeps out to exitDir.runoutDist.
//   sampleGroundFn(px, py, refZ, waterCheckHeight) -> GroundSampleResult
//   sweepHullFn(x0, y0, z0, x1, y1, z1, boxHalfXY, hullBottomZ, hullTopZ) -> HullSweepResult
template <typename GroundFn, typename SweepFn>
inline ExitDirectionEval EvaluateExitDirection(const BuildingExitSpec& spec, const ExitDirectionSpec& exitDir,
	float originX, float originY, float originZ, float worldExitYawDeg,
	GroundFn&& sampleGroundFn, SweepFn&& sweepHullFn)
{
	ExitDirectionEval out;
	if (!spec.valid || exitDir.runoutDist <= 0.0f)
	{
		out.reason = ExitRejectReason::InvalidSpec;
		return out;
	}

	const float rad = worldExitYawDeg * kDegToRad;
	const float dirX = std::cos(rad);
	const float dirY = std::sin(rad);
	const float boxHalf = CorridorHalfExtentForAxisAlignedBox(spec.laneHalfWidth, dirX, dirY);

	// Build strictly increasing sample distances covering groundStartDist .. runoutDist,
	// always including footprintEdgeDist (when inside runoutDist) and exact runoutDist.
	constexpr int kMaxSamples = 12;
	float dists[kMaxSamples];
	int count = 0;
	auto pushDist = [&](float d)
	{
		if (d <= 0.0f || d > exitDir.runoutDist + 0.5f)
			return;
		if (d > exitDir.runoutDist)
			d = exitDir.runoutDist;
		for (int i = 0; i < count; ++i)
		{
			if (std::fabs(dists[i] - d) < 12.0f)
				return;
		}
		if (count < kMaxSamples)
			dists[count++] = d;
	};
	const float step = spec.groundSampleStep > 32.0f ? spec.groundSampleStep : 200.0f;
	for (float d = spec.groundStartDist; d < exitDir.runoutDist - 12.0f; d += step)
		pushDist(d);
	if (exitDir.footprintEdgeDist > spec.sweepStartDist + 16.0f && exitDir.footprintEdgeDist < exitDir.runoutDist - 12.0f)
		pushDist(exitDir.footprintEdgeDist);
	pushDist(exitDir.runoutDist);
	for (int a = 1; a < count; ++a)
	{
		const float key = dists[a];
		int b = a - 1;
		while (b >= 0 && dists[b] > key)
		{
			dists[b + 1] = dists[b];
			--b;
		}
		dists[b + 1] = key;
	}

	float prevD = (std::min)(spec.sweepStartDist, dists[0] * 0.5f);
	float prevX = originX + dirX * prevD;
	float prevY = originY + dirY * prevD;
	float prevZ = originZ;

	for (int i = 0; i < count; ++i)
	{
		const float d = dists[i];
		const float px = originX + dirX * d;
		const float py = originY + dirY * d;

		const GroundSampleResult gp = sampleGroundFn(px, py, prevZ, spec.waterCheckHeight);
		if (gp.startSolid || !gp.hit || gp.hitSky || !std::isfinite(gp.groundZ) || !std::isfinite(gp.normalZ))
		{
			out.clearDistance = prevD;
			out.footprintClear = (out.clearDistance >= exitDir.footprintEdgeDist);
			out.reason = ExitRejectReason::NoGroundOrVoid;
			return out;
		}
		if (gp.inWater)
		{
			out.clearDistance = prevD;
			out.footprintClear = (out.clearDistance >= exitDir.footprintEdgeDist);
			out.reason = ExitRejectReason::WaterBlocked;
			return out;
		}
		const float stepDrop = prevZ - gp.groundZ;
		const float stepRise = gp.groundZ - prevZ;
		const float totalDrop = originZ - gp.groundZ;
		const float totalRise = gp.groundZ - originZ;
		if (stepDrop > spec.maxStepDrop || totalDrop > spec.maxTotalDrop)
		{
			out.clearDistance = prevD;
			out.footprintClear = (out.clearDistance >= exitDir.footprintEdgeDist);
			out.reason = ExitRejectReason::CliffDrop;
			return out;
		}
		if (gp.normalZ < spec.minGroundNormalZ || stepRise > spec.maxStepRise || totalRise > spec.maxTotalRise)
		{
			out.clearDistance = prevD;
			out.footprintClear = (out.clearDistance >= exitDir.footprintEdgeDist);
			out.reason = ExitRejectReason::SlopeTooSteep;
			return out;
		}

		const HullSweepResult sp = sweepHullFn(prevX, prevY, prevZ, px, py, gp.groundZ,
			boxHalf, spec.hullBottomZ, spec.hullTopZ);
		if (sp.startSolid || sp.fraction < 1.0f)
		{
			const float frac = sp.startSolid ? 0.0f : (std::max)(0.0f, (std::min)(1.0f, sp.fraction));
			out.clearDistance = prevD + frac * (d - prevD);
			out.footprintClear = (out.clearDistance >= exitDir.footprintEdgeDist);
			out.reason = ExitRejectReason::ObstacleBlocked;
			out.blockerClass = sp.blockerClass;
			return out;
		}

		prevD = d;
		prevX = px;
		prevY = py;
		prevZ = gp.groundZ;
	}

	out.clear = true;
	out.footprintClear = true;
	out.clearDistance = exitDir.runoutDist;
	out.reason = ExitRejectReason::Clear;
	return out;
}

// Evaluates candidate building yaws around frontYawDeg and picks the best yaw satisfying spec.
// Returns hasClearYaw == false if NO yaw offers a valid grounded, unobstructed exit (caller must reject spot).
template <typename GroundFn, typename SweepFn>
inline ExitYawSelection SelectBestExitYaw(const BuildingExitSpec& spec,
	float originX, float originY, float originZ, float frontYawDeg,
	GroundFn&& sampleGroundFn, SweepFn&& sweepHullFn)
{
	ExitYawSelection best;
	best.totalExits = spec.exitCount;
	if (!spec.valid || spec.exitCount <= 0 || spec.turnCount <= 0)
	{
		best.rejectReason = ExitRejectReason::InvalidSpec;
		return best;
	}

	const float baseFront = std::isfinite(frontYawDeg) ? frontYawDeg : 0.0f;
	float bestScore = -1.0e30f;
	bool sawRejection = false;

	for (int ti = 0; ti < spec.turnCount; ++ti)
	{
		const float turn = spec.turns[ti];
		const float buildingYaw = NormalizeAngleDeg(baseFront + spec.preferredBuildingYawOffsetDeg + turn);

		int clearCount = 0;
		bool allRequiredOk = true;
		bool allFootprintsOk = true;
		bool frontOk = false;
		float minClear = 1.0e9f;

		for (int ei = 0; ei < spec.exitCount; ++ei)
		{
			const ExitDirectionSpec& ed = spec.exits[ei];
			const float worldExitYaw = NormalizeAngleDeg(buildingYaw + ed.localYawOffsetDeg);
			const ExitDirectionEval ev = EvaluateExitDirection(
				spec, ed, originX, originY, originZ, worldExitYaw, sampleGroundFn, sweepHullFn);

			if (ev.clearDistance < minClear)
				minClear = ev.clearDistance;
			if (ev.clear)
			{
				++clearCount;
				if (ei == 0)
					frontOk = true;
			}
			else
			{
				if (ed.required)
					allRequiredOk = false;
				if (!sawRejection)
				{
					sawRejection = true;
					best.rejectReason = ev.reason;
					best.firstBlockerClass = ev.blockerClass;
				}
			}
			if (!ev.footprintClear)
				allFootprintsOk = false;
		}

		const bool admissible = allRequiredOk &&
			clearCount >= spec.requiredClearExits &&
			(!spec.requireFootprintOnAllExits || allFootprintsOk);
		if (!admissible)
			continue;

		const bool allClear = (clearCount == spec.exitCount);
		const float score = (allClear ? 100000.0f : 0.0f) +
			static_cast<float>(clearCount) * 10000.0f +
			(frontOk ? 2000.0f : 0.0f) +
			minClear -
			std::fabs(turn) * 5.0f;

		if (!best.hasClearYaw || score > bestScore)
		{
			best.hasClearYaw = true;
			best.allExitsClear = allClear;
			best.frontExitClear = frontOk;
			best.clearExits = clearCount;
			best.chosenYawDeg = buildingYaw;
			best.chosenTurnDeg = turn;
			best.minClearDistance = minClear;
			best.rejectReason = ExitRejectReason::Clear;
			bestScore = score;
		}

		// Optimal fast path: preferred orientation is 100% clear on every exit.
		if (allClear && ti == 0)
			break;
	}

	return best;
}

// ============================================================================
// Barracks OBB Containment & Verified External Egress Anchor Resolver
// ============================================================================
// Solves infantry bots spawning/standing inside a friendly barracks OBB (where
// the outer OBB spans raised foundations/doorway bays ~150+ HU beyond the spawn
// spots) without ever blindly walking to the nearest unchecked OBB edge.

constexpr float kBarracksContainPadXY = 24.0f;
constexpr float kBarracksContainMinDz = -64.0f;
constexpr float kBarracksContainMaxDz = 144.0f; // floor +16..28, spawn +68..82; excludes roof (~+220..260)
constexpr float kBarracksEgressMargin = 64.0f;  // strictly outside ApplyBuildingDetours' 48-HU box pad
constexpr float kBarracksEgressMaxDrop = 128.0f;
constexpr float kBarracksEgressMaxRise = 40.0f;
constexpr float kBarracksEgressMinNormalZ = 0.70f;
constexpr float kBarracksEgressNavMaxDz = 48.0f;
constexpr int kMaxBarracksEgressWaypoints = 5;
constexpr int kMaxBarracksEgressCandidates = 48;

inline bool IsBarracksClassName(const char* className)
{
	if (className == nullptr)
		return false;
	return std::strncmp(className, "emp_building_", 13) == 0 &&
		std::strstr(className, "barracks") != nullptr &&
		std::strstr(className, "physbox") == nullptr &&
		std::strstr(className, "panel") == nullptr;
}

struct Point3D
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

struct BarracksObb
{
	float originX = 0.0f;
	float originY = 0.0f;
	float originZ = 0.0f;
	float yawDeg = 0.0f;
	float minX = 0.0f;
	float minY = 0.0f;
	float minZ = 0.0f;
	float maxX = 0.0f;
	float maxY = 0.0f;
	float maxZ = 0.0f;
	int team = -1;
	int entIndex = -1;
};

inline void WorldToBarracksLocal(const BarracksObb& obb, float wx, float wy, float wz,
	float& lx, float& ly, float& lz)
{
	const float rad = obb.yawDeg * kDegToRad;
	const float cs = std::cos(rad);
	const float sn = std::sin(rad);
	const float dx = wx - obb.originX;
	const float dy = wy - obb.originY;
	lx = dx * cs + dy * sn;
	ly = -dx * sn + dy * cs;
	lz = wz - obb.originZ;
}

inline void BarracksLocalToWorld(const BarracksObb& obb, float lx, float ly, float lz,
	float& wx, float& wy, float& wz)
{
	const float rad = obb.yawDeg * kDegToRad;
	const float cs = std::cos(rad);
	const float sn = std::sin(rad);
	wx = obb.originX + lx * cs - ly * sn;
	wy = obb.originY + lx * sn + ly * cs;
	wz = obb.originZ + lz;
}

inline bool IsPointInsideBarracksObb(const BarracksObb& obb, float wx, float wy, float wz,
	float padXY = kBarracksContainPadXY)
{
	if (obb.maxX <= obb.minX || obb.maxY <= obb.minY)
		return false;
	const float dz = wz - obb.originZ;
	if (dz < kBarracksContainMinDz || dz > kBarracksContainMaxDz)
		return false;
	float lx = 0.0f, ly = 0.0f, lz = 0.0f;
	WorldToBarracksLocal(obb, wx, wy, wz, lx, ly, lz);
	if (obb.maxZ > obb.minZ && (lz < obb.minZ - 16.0f || lz > obb.maxZ + 32.0f))
		return false;
	return lx >= obb.minX - padXY && lx <= obb.maxX + padXY &&
		ly >= obb.minY - padXY && ly <= obb.maxY + padXY;
}

// Strict friendly-only containment check: enemy barracks collisions remain untouched.
inline bool IsInsideFriendlyBarracksObb(const BarracksObb& obb, int botTeam,
	float wx, float wy, float wz, float padXY = kBarracksContainPadXY)
{
	if ((botTeam != 2 && botTeam != 3) || obb.team != botTeam)
		return false;
	return IsPointInsideBarracksObb(obb, wx, wy, wz, padXY);
}

struct BarracksEgressCandidate
{
	int sideIndex = 0; // 0=+X, 1=-X, 2=+Y, 3=-Y
	bool isDogleg = false;
	int waypointCount = 0; // 1..kMaxBarracksEgressWaypoints; last is external anchor
	Point3D waypoints[kMaxBarracksEgressWaypoints]{};
};

// Generates deterministic egress candidates across all 4 OBB faces (bot-aligned and doorway-centered
// direct exits plus interior around-baffle doglegs for NF/BE barracks interiors).
inline int BuildBarracksEgressCandidates(const BarracksObb& obb,
	float botX, float botY, float botFloorZ,
	BarracksEgressCandidate outCandidates[kMaxBarracksEgressCandidates],
	float egressMargin = kBarracksEgressMargin)
{
	float lx = 0.0f, ly = 0.0f, lz = 0.0f;
	WorldToBarracksLocal(obb, botX, botY, botFloorZ, lx, ly, lz);
	const float margin = egressMargin > 16.0f ? egressMargin : kBarracksEgressMargin;

	const float spanX = obb.maxX - obb.minX;
	const float spanY = obb.maxY - obb.minY;
	const float midX = 0.5f * (obb.minX + obb.maxX);
	const float midY = 0.5f * (obb.minY + obb.maxY);
	const float insetX = (std::min)(32.0f, spanX * 0.25f);
	const float insetY = (std::min)(32.0f, spanY * 0.25f);
	const float clampX = (std::max)(obb.minX + insetX, (std::min)(obb.maxX - insetX, lx));
	const float clampY = (std::max)(obb.minY + insetY, (std::min)(obb.maxY - insetY, ly));

	int count = 0;
	auto toWorld = [&](float localX, float localY, float worldZ) -> Point3D
	{
		Point3D pt;
		float wzUnused = 0.0f;
		BarracksLocalToWorld(obb, localX, localY, 0.0f, pt.x, pt.y, wzUnused);
		pt.z = worldZ;
		return pt;
	};
	auto addDirect = [&](int side, float localX, float localY)
	{
		if (count >= kMaxBarracksEgressCandidates)
			return;
		const Point3D anchor = toWorld(localX, localY, botFloorZ);
		for (int i = 0; i < count; ++i)
		{
			if (!outCandidates[i].isDogleg && outCandidates[i].sideIndex == side && outCandidates[i].waypointCount == 1)
			{
				const float dx = outCandidates[i].waypoints[0].x - anchor.x;
				const float dy = outCandidates[i].waypoints[0].y - anchor.y;
				if (dx * dx + dy * dy < 24.0f * 24.0f)
					return;
			}
		}
		BarracksEgressCandidate& c = outCandidates[count++];
		c = BarracksEgressCandidate{};
		c.sideIndex = side;
		c.isDogleg = false;
		c.waypointCount = 1;
		c.waypoints[0] = anchor;
	};

	// Direct single-leg candidates on all 4 OBB faces (bot-aligned + doorway-centered).
	// Side 0: +X, Side 1: -X, Side 2: +Y, Side 3: -Y.
	// Note: BE imp_barracks has a center door pillar at local y=[-10..+10] with double doors at
	// y=[-85..-10] (center -48) and y=[+10..+85] (center +48), whereas NF nf_barracks has a single
	// wide doorway at y=[-61..+100] (center +20; +48 is clear on both).
	auto addDoorwayDirect = [&](int side, float extX)
	{
		addDirect(side, extX, clampY);
		addDirect(side, extX, midY);
		if (midY + 20.0f <= obb.maxY - insetY)
			addDirect(side, extX, midY + 20.0f);
		if (midY + 48.0f <= obb.maxY - insetY)
			addDirect(side, extX, midY + 48.0f);
		if (midY - 48.0f >= obb.minY + insetY)
			addDirect(side, extX, midY - 48.0f);
	};
	addDoorwayDirect(0, obb.maxX + margin);
	addDoorwayDirect(1, obb.minX - margin);

	addDirect(2, clampX, obb.maxY + margin);
	addDirect(2, midX, obb.maxY + margin);

	addDirect(3, clampX, obb.minY - margin);
	addDirect(3, midX, obb.minY - margin);

	// Interior foyer-alignment & around-baffle dogleg candidates for full-size barracks.
	// Verified against models_legacy_dir.vpk:
	//   NF nf_barracks.phy:  baffles x=+/-232 y=[-93..+131], outer walls y=[-234..+272], doors x=+/-328 y=[-61..+100].
	//   BE imp_barracks.phy: baffles x=-211 y=[-88..+88] & x=+182 y=[-84..+44], bunks x=[-115..+87] y=+/-110..200,
	//                        divider x=+69 y=+/-60..192, outer walls y=+/-192, doors x=+/-357 y=[-85..-10] & [+10..+85].
	if (spanX >= 700.0f && spanY >= 500.0f)
	{
		const float laneYs[4] = { midY + 168.0f, midY - 156.0f, midY + 136.0f, midY - 136.0f };
		auto addDogleg = [&](int side, const Point3D* pts, int n)
		{
			if (count >= kMaxBarracksEgressCandidates || n <= 0 || n > kMaxBarracksEgressWaypoints)
				return;
			BarracksEgressCandidate& c = outCandidates[count++];
			c = BarracksEgressCandidate{};
			c.sideIndex = side;
			c.isDogleg = true;
			c.waypointCount = n;
			for (int i = 0; i < n; ++i)
				c.waypoints[i] = pts[i];
		};

		for (int dirSign = 1; dirSign >= -1; dirSign -= 2)
		{
			const int side = dirSign > 0 ? 0 : 1;
			// local x = +/-260 lies cleanly in the foyer between baffle (<=236) and outer door (>=320) on both NF and BE.
			const float foyerX = midX + static_cast<float>(dirSign) * 260.0f;
			const float extX = dirSign > 0 ? (obb.maxX + margin) : (obb.minX - margin);
			const float doorPosY = (midY + 48.0f <= obb.maxY - insetY) ? (midY + 48.0f) : midY;
			const float doorNegY = (midY - 48.0f >= obb.minY + insetY) ? (midY - 48.0f) : midY;
			const float doorNfY = (midY + 20.0f <= obb.maxY - insetY) ? (midY + 20.0f) : midY;

			// 2-leg foyer alignment for bots already past the baffle (or lined up laterally with the door).
			const float foyerDoorYs[2] = { doorPosY, doorNegY };
			for (float dy : foyerDoorYs)
			{
				Point3D pts[2];
				pts[0] = toWorld(clampX, dy, botFloorZ);
				pts[1] = toWorld(extX, dy, botFloorZ);
				if (std::fabs(ly - dy) > 16.0f)
					addDogleg(side, pts, 2);
				Point3D fpts[2];
				fpts[0] = toWorld(foyerX, dy, botFloorZ);
				fpts[1] = toWorld(extX, dy, botFloorZ);
				if (std::fabs(lx - foyerX) > 20.0f || std::fabs(ly - dy) > 16.0f)
					addDogleg(side, fpts, 2);
			}

			// Around-baffle doglegs:
			// (a) direct side-step from clamped roomX (NF spawns and BE near-baffle spawns such as emp_coast #29),
			// (b) center-aisle walk to roomX = midX +/- 148 first (clears BE bunk beds & divider from center room).
			const float roomXClamped = (std::max)(midX - 165.0f, (std::min)(midX + 165.0f, lx));
			const float roomXAisle = midX + static_cast<float>(dirSign) * 148.0f;
			for (int li = 0; li < 4; ++li)
			{
				const float laneY = laneYs[li];
				if (laneY <= obb.minY + 32.0f || laneY >= obb.maxY - 32.0f)
					continue;
				// +Y lanes pair with +48 (clear on BOTH NF and BE); -Y lanes pair with -48 (BE) or +20 (NF).
				const float doorY = (laneY >= midY) ? doorPosY : ((li == 1) ? doorNfY : doorNegY);

				{
					Point3D pts[kMaxBarracksEgressWaypoints];
					int wn = 0;
					if (std::fabs(ly - laneY) > 24.0f || std::fabs(lx - roomXClamped) > 24.0f)
						pts[wn++] = toWorld(roomXClamped, laneY, botFloorZ);
					pts[wn++] = toWorld(foyerX, laneY, botFloorZ);
					pts[wn++] = toWorld(foyerX, doorY, botFloorZ);
					pts[wn++] = toWorld(extX, doorY, botFloorZ);
					addDogleg(side, pts, wn);
				}

				if (std::fabs(lx - roomXAisle) > 4.0f && std::fabs(roomXAisle - roomXClamped) > 12.0f)
				{
					Point3D pts[kMaxBarracksEgressWaypoints];
					int wn = 0;
					pts[wn++] = toWorld(roomXAisle, clampY, botFloorZ);
					if (std::fabs(clampY - laneY) > 20.0f)
						pts[wn++] = toWorld(roomXAisle, laneY, botFloorZ);
					pts[wn++] = toWorld(foyerX, laneY, botFloorZ);
					pts[wn++] = toWorld(foyerX, doorY, botFloorZ);
					pts[wn++] = toWorld(extX, doorY, botFloorZ);
					addDogleg(side, pts, wn);
				}
			}
		}
	}

	return count;
}

struct BarracksEgressAnchorProbe
{
	bool groundHit = false;
	bool groundStartSolid = false;
	bool groundHitSky = false;
	bool inWater = false;
	float groundZ = 0.0f;
	float normalZ = 0.0f;
	bool standClear = false;
	bool hasNavMesh = false;
	Point3D navAnchor{};
	bool navCanReachGoal = true;
};

struct BarracksEgressResult
{
	bool found = false;
	int sideIndex = -1;
	bool isDogleg = false;
	int waypointCount = 0;
	Point3D waypoints[kMaxBarracksEgressWaypoints]{};
	Point3D externalAnchor{};
	float totalPathDist = 0.0f;
};

// Selects a deterministic, verified external NavMesh egress anchor outside a friendly barracks OBB.
// Never blindly picks the closest OBB edge: rejects any candidate whose anchor lacks solid walkable
// ground (void/cliff/water), is obstructed right outside the OBB, fails NavMesh attachment, snaps
// back inside the barracks OBB, or fails any player-hull trace leg along the egress path.
//   probeAnchorFn(ax, ay, botFloorZ) -> BarracksEgressAnchorProbe
//   traceHullLegFn(x0, y0, z0, x1, y1, z1) -> bool (true iff 32x32x72 player hull can traverse leg)
template <typename AnchorFn, typename HullLegFn>
inline BarracksEgressResult SelectBestBarracksEgress(const BarracksObb& obb,
	float botX, float botY, float botFloorZ,
	bool hasGoal, float goalX, float goalY,
	AnchorFn&& probeAnchorFn, HullLegFn&& traceHullLegFn,
	float egressMargin = kBarracksEgressMargin)
{
	BarracksEgressResult best;
	BarracksEgressCandidate candidates[kMaxBarracksEgressCandidates];
	const int candCount = BuildBarracksEgressCandidates(obb, botX, botY, botFloorZ, candidates, egressMargin);

	// Deduplicate external anchor probes across candidates sharing the same doorway anchor.
	struct CachedAnchorProbe
	{
		float x = 0.0f;
		float y = 0.0f;
		BarracksEgressAnchorProbe probe{};
	};
	constexpr int kMaxCachedAnchors = 24;
	CachedAnchorProbe probeCache[kMaxCachedAnchors]{};
	int probeCacheCount = 0;
	BarracksEgressAnchorProbe overflowProbe{};
	auto probeAnchorCached = [&](float ax, float ay) -> const BarracksEgressAnchorProbe&
	{
		for (int i = 0; i < probeCacheCount; ++i)
		{
			const float dx = probeCache[i].x - ax;
			const float dy = probeCache[i].y - ay;
			if (dx * dx + dy * dy < 1.0f)
				return probeCache[i].probe;
		}
		if (probeCacheCount < kMaxCachedAnchors)
		{
			CachedAnchorProbe& entry = probeCache[probeCacheCount++];
			entry.x = ax;
			entry.y = ay;
			entry.probe = probeAnchorFn(ax, ay, botFloorZ);
			return entry.probe;
		}
		overflowProbe = probeAnchorFn(ax, ay, botFloorZ);
		return overflowProbe;
	};

	float bestScore = -1.0e30f;
	for (int ci = 0; ci < candCount; ++ci)
	{
		const BarracksEgressCandidate& cand = candidates[ci];
		if (cand.waypointCount <= 0 || cand.waypointCount > kMaxBarracksEgressWaypoints)
			continue;
		const Point3D& rawAnchor = cand.waypoints[cand.waypointCount - 1];
		const BarracksEgressAnchorProbe& ap = probeAnchorCached(rawAnchor.x, rawAnchor.y);

		if (ap.groundStartSolid || !ap.groundHit || ap.groundHitSky || ap.inWater)
			continue;
		if (!std::isfinite(ap.groundZ) || !std::isfinite(ap.normalZ))
			continue;
		if (ap.normalZ < kBarracksEgressMinNormalZ)
			continue;
		const float drop = botFloorZ - ap.groundZ;
		const float rise = ap.groundZ - botFloorZ;
		if (drop > kBarracksEgressMaxDrop || rise > kBarracksEgressMaxRise)
			continue;
		if (!ap.standClear || !ap.hasNavMesh)
			continue;
		if (!std::isfinite(ap.navAnchor.x) || !std::isfinite(ap.navAnchor.y) || !std::isfinite(ap.navAnchor.z))
			continue;
		if (std::fabs(ap.navAnchor.z - ap.groundZ) > kBarracksEgressNavMaxDz)
			continue;
		// The resolved navmesh anchor MUST lie strictly outside the barracks OBB.
		if (IsPointInsideBarracksObb(obb, ap.navAnchor.x, ap.navAnchor.y, ap.navAnchor.z, 0.0f))
			continue;

		// Verify every player-hull segment from bot position through interior waypoints to navAnchor.
		float prevX = botX;
		float prevY = botY;
		float prevZ = botFloorZ;
		float pathDist = 0.0f;
		bool legsClear = true;
		Point3D resolved[kMaxBarracksEgressWaypoints]{};
		for (int wi = 0; wi < cand.waypointCount; ++wi)
		{
			const Point3D dst = (wi + 1 == cand.waypointCount) ? ap.navAnchor : cand.waypoints[wi];
			if (!traceHullLegFn(prevX, prevY, prevZ, dst.x, dst.y, dst.z))
			{
				legsClear = false;
				break;
			}
			const float dx = dst.x - prevX;
			const float dy = dst.y - prevY;
			pathDist += std::sqrt(dx * dx + dy * dy);
			resolved[wi] = dst;
			prevX = dst.x;
			prevY = dst.y;
			prevZ = dst.z;
		}
		if (!legsClear)
			continue;

		float goalDist = 0.0f;
		if (hasGoal && std::isfinite(goalX) && std::isfinite(goalY))
		{
			const float gx = goalX - ap.navAnchor.x;
			const float gy = goalY - ap.navAnchor.y;
			goalDist = std::sqrt(gx * gx + gy * gy);
		}
		const float score = (ap.navCanReachGoal ? 100000.0f : 0.0f) -
			(cand.isDogleg ? 80.0f : 0.0f) -
			pathDist -
			0.5f * goalDist;

		if (!best.found || score > bestScore)
		{
			best.found = true;
			best.sideIndex = cand.sideIndex;
			best.isDogleg = cand.isDogleg;
			best.waypointCount = cand.waypointCount;
			for (int wi = 0; wi < cand.waypointCount; ++wi)
				best.waypoints[wi] = resolved[wi];
			best.externalAnchor = ap.navAnchor;
			best.totalPathDist = pathDist;
			bestScore = score;
		}
	}

	return best;
}

} // namespace EmpiresBuildingExit

#endif // RCBOT_EMPIRES_BUILDING_EXIT_H
