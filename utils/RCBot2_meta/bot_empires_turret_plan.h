// Pure-C++ planner for Engineer refinery turret type and spot layout (TODO 5.31).
// Normal maps: 1 MG turret (anti-infantry, built first) + 1 ML turret (anti-vehicle, kit item 2).
// emp_rainbowroad: 1 MG turret + up to 4 ML turrets in a defensive line across the lane.
#ifndef __BOT_EMPIRES_TURRET_PLAN_H__
#define __BOT_EMPIRES_TURRET_PLAN_H__

#include <cmath>
#include <cstring>

namespace EmpiresTurretPlan
{
constexpr int kItemMGTurret = 1;
constexpr int kItemMLTurret = 2;

struct RefineryTurretTarget
{
	int maxMG = 1;
	int maxML = 1;
	float countRadius = 600.0f;
	bool lineFormation = false;
};

struct TurretDecision
{
	bool shouldBuild = false;
	int buildItem = kItemMGTurret; // 1 = MG, 2 = ML
	int slotIndex = 0;             // 0..4 for lineFormation; 0..1 for standard
	float yawOffsetDeg = 0.0f;     // angular offset around refinery for standard maps
	float lateralOffset = 0.0f;    // lateral offset perpendicular to frontYaw for lineFormation
};

inline bool IsRainbowroadMap(const char* mapName)
{
	if (mapName == nullptr)
		return false;
	for (const char* p = mapName; *p != '\0'; ++p)
	{
		// Case-insensitive substring check for "rainbowroad".
		static const char kNeedle[] = "rainbowroad";
		std::size_t i = 0;
		while (kNeedle[i] != '\0' && p[i] != '\0')
		{
			char c = p[i];
			if (c >= 'A' && c <= 'Z')
				c = static_cast<char>(c - 'A' + 'a');
			if (c != kNeedle[i])
				break;
			++i;
		}
		if (kNeedle[i] == '\0')
			return true;
	}
	return false;
}

inline RefineryTurretTarget TargetForMap(const char* mapName)
{
	RefineryTurretTarget target;
	if (IsRainbowroadMap(mapName))
	{
		target.maxMG = 1;
		target.maxML = 4;
		target.countRadius = 750.0f;
		target.lineFormation = true;
	}
	return target;
}

inline float AngleDiffDeg(float a, float b)
{
	float d = std::fmod(std::fabs(a - b), 360.0f);
	return d > 180.0f ? 360.0f - d : d;
}

// Decides which turret type (MG=1, ML=2) and offset to build next at a refinery.
// MG is always built first when missing so solo infantry cannot take out the refinery;
// once an MG stands, ML turrets are built to counter vehicles.
inline TurretDecision PlanNextRefineryTurret(const RefineryTurretTarget& target, int nearMG, int nearML,
	float frontYawDeg, bool haveEnemyHome, float enemyYawDeg, int attempt)
{
	TurretDecision out;
	if (nearMG < target.maxMG)
	{
		out.shouldBuild = true;
		out.buildItem = kItemMGTurret;
		out.slotIndex = 0;
	}
	else if (nearML < target.maxML)
	{
		out.shouldBuild = true;
		out.buildItem = kItemMLTurret;
		out.slotIndex = nearML + 1;
	}
	else
	{
		return out;
	}

	static const float kTurn[] = {0.0f, 45.0f, -45.0f, 90.0f, -90.0f};
	const int turnIndex = attempt >= 0 ? (attempt % 5) : 0;

	if (target.lineFormation)
	{
		// Defensive line across the lane: MG in the middle, ML turrets fanning out on both sides.
		static const float kLineOffsets[] = {0.0f, -220.0f, 220.0f, -440.0f, 440.0f};
		const int idx = (out.slotIndex + turnIndex) % 5;
		out.lateralOffset = kLineOffsets[idx];
		out.yawOffsetDeg = 0.0f;
	}
	else
	{
		if (nearMG + nearML > 0)
		{
			// Second turret (normally ML): place 70 deg off the first, preferring the sheltered side
			// covered by the refinery wall when enemy direction is known.
			float side = 70.0f;
			if (haveEnemyHome)
				side = AngleDiffDeg(frontYawDeg + 70.0f, enemyYawDeg) >= AngleDiffDeg(frontYawDeg - 70.0f, enemyYawDeg)
					? 70.0f
					: -70.0f;
			out.yawOffsetDeg = side + kTurn[turnIndex];
		}
		else
		{
			out.yawOffsetDeg = kTurn[turnIndex];
		}
	}
	return out;
}

inline const char* TurretClassForItem(int buildItem)
{
	return buildItem == kItemMLTurret ? "emp_building_mlturret" : "emp_building_mgturret";
}

inline const char* TurretPartForItem(int buildItem)
{
	return buildItem == kItemMLTurret ? "mlturret" : "mgturret";
}

inline const char* TurretLabelForItem(int buildItem)
{
	return buildItem == kItemMLTurret ? "ml" : "mg";
}

// AP 4 (TODO 3): Engineers standing on an elevated ledge above a ground turret spot
// (e.g. z=64 over z=8) place the turret down below and then fail to build it because
// the ledge blocks the 100-HU engineer-kit ray. Enforce tight same-level elevation.
constexpr float kMaxTurretPlaceDz = 32.0f;
constexpr float kMaxTurretArriveDz = 36.0f;

// TODO 3.6b: Reject turret stand/placement spots perched right on a lethal void or
// steep cliff rim (e.g. emp_rainbowroad_b4 outer refinery platform corners at y=±1664).
constexpr float kTurretVoidMargin = 64.0f;
constexpr float kMaxTurretRimDrop = 64.0f;

inline bool IsTurretElevationValid(const float engineerZ, const float targetZ)
{
	return std::fabs(targetZ - engineerZ) <= kMaxTurretPlaceDz;
}

inline bool IsTurretRimFloorSafe(const float centerZ, const bool groundHit[4], const float groundZ[4])
{
	for (int i = 0; i < 4; ++i)
	{
		if (!groundHit[i])
			return false;
		if ((centerZ - groundZ[i]) > kMaxTurretRimDrop)
			return false;
	}
	return true;
}

// Heavy cost penalty in findEmpiresBuildStandSpot when a candidate stand spot sits
// significantly above or below the building's base (prefers ground beside a turret
// over a 56-HU bunker ledge above it).
inline float StandSpotElevationPenaltySq(const float spotZ, const float buildingZ)
{
	const float dz = std::fabs(spotZ - buildingZ);
	if (dz <= kMaxTurretPlaceDz)
		return 0.0f;
	const float excess = dz - kMaxTurretPlaceDz;
	return 800.0f * 800.0f + excess * excess * 400.0f;
}

// AP 4: Wall build-up occlusion recovery state machine: cycles side flip and lateral
// tangent offset (-1, 0, +1) when a neighbor wall piece or resource point blocks the ray.
struct WallBuildReposition
{
	bool sideFlip = false;
	int tangentStep = 0; // 0 = midpoint, 1 = q1 (-28%), 2 = q3 (+28%)
};

inline WallBuildReposition NextWallBuildReposition(const bool curSideFlip, const int curTangentStep)
{
	// Order: (false,0) -> (true,0) -> (true,1) -> (true,2) -> (false,1) -> (false,2) -> (false,0)
	if (!curSideFlip && curTangentStep == 0)
		return {true, 0};
	if (curSideFlip && curTangentStep == 0)
		return {true, 1};
	if (curSideFlip && curTangentStep == 1)
		return {true, 2};
	if (curSideFlip && curTangentStep == 2)
		return {false, 1};
	if (!curSideFlip && curTangentStep == 1)
		return {false, 2};
	return {false, 0};
}

// Refinery wall click stand-off: 70 HU clipped the engineer's player box in CompleteWalls on try=0
// (Coast 20261209-141151: every segment failed try=0 and succeeded at 90 HU). 92..116 HU keeps the
// engineer clear of the wall box while staying inside the kit's 150-HU 3D ray (~112..132 HU from eye).
inline float WallPointStandDistance(const int tries)
{
	const int clamped = tries < 0 ? 0 : tries;
	const float dist = 92.0f + 12.0f * static_cast<float>(clamped);
	return dist < 116.0f ? dist : 116.0f;
}

// Bounded recovery when a wall chain loses kit+0x5c4 mid-placement (e.g. combat interruption):
// prevents 360-second infinite point-0 <-> point-1 loops (Coast/Palmbay/Crossroads/Canyon logs).
enum class WallChainLossAction
{
	RETRY_PREV_POINT = 0,
	BUILD_PLACED_PIECES = 1,
	ABORT_JOB = 2
};

constexpr int kMaxWallChainLosses = 3;

inline WallChainLossAction EvaluateWallChainLoss(const int chainLosses, const int piecesPlaced,
	const int maxChainLosses = kMaxWallChainLosses)
{
	const int limit = maxChainLosses > 0 ? maxChainLosses : 1;
	if (chainLosses < limit)
		return WallChainLossAction::RETRY_PREV_POINT;
	return piecesPlaced > 0 ? WallChainLossAction::BUILD_PLACED_PIECES : WallChainLossAction::ABORT_JOB;
}

// Required clearance from existing buildings when placing refinery wall segments so walls never
// encroach on vehicle factory ramps, barracks doorways, or repair pad entries (TODO 5.9).
// Returns 0 for non-building sub-volumes (physbox/panel) so callers skip them.
inline float BuildingWallClearance(const char* className)
{
	if (className == nullptr || std::strncmp(className, "emp_building_", 13) != 0)
		return 0.0f;
	if (std::strstr(className, "physbox") != nullptr || std::strstr(className, "panel") != nullptr)
		return 0.0f;
	if (std::strstr(className, "vehiclefactory") != nullptr)
		return 520.0f;
	if (std::strstr(className, "barracks") != nullptr || std::strstr(className, "repairstation") != nullptr)
		return 240.0f;
	if (std::strstr(className, "radar") != nullptr || std::strstr(className, "armory") != nullptr)
		return 160.0f;
	if (std::strstr(className, "turret") != nullptr)
		return 85.0f;
	return 120.0f;
}

// Non-solid trigger/volume classes ignored by deployable build-up world-LOS probes
// (Coast 20261209-141151: emp_resource_point returned frac=0.00 during active wall welding).
inline bool IsDeployableTraceIgnoredClass(const char* className)
{
	if (className == nullptr || className[0] == '\0')
		return false;
	return std::strcmp(className, "emp_resource_point") == 0 ||
		std::strcmp(className, "emp_cap_point") == 0 ||
		std::strcmp(className, "emp_eng_restrict") == 0 ||
		std::strcmp(className, "emp_comm_restrict") == 0 ||
		std::strcmp(className, "emp_building_vehicle_physbox") == 0 ||
		std::strncmp(className, "trigger_", 8) == 0;
}

// During stage-5 wall build-up, use navmesh navigation (with ApplyBuildingDetours around finished
// solid walls & refinery turrets) whenever the bot is outside kit welding reach and not already
// beside the chosen work stand (prevents pressing straight into a finished wall on side-flip).
inline bool ShouldNavigateToWallBuildSpot(const float distToWork, const float eyeDistToTarget)
{
	return distToWork > 65.0f && eyeDistToTarget > 95.0f;
}
} // namespace EmpiresTurretPlan

#endif
