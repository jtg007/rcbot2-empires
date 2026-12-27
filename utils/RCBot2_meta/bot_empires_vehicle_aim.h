// Pure-C++ turret alignment gating, cannon/missile/MG ballistics, 1-tick fire-group switch guard,
// and cross-group turret weapon/ammo summarization (TODO 3.21 / 3.21a / 3.10f).
// SDK-free so it can be unit-tested offline (scripts/run_vehicle_aim_tests.sh).
#ifndef BOT_EMPIRES_VEHICLE_AIM_H
#define BOT_EMPIRES_VEHICLE_AIM_H

#include "bot_empires_combat_aim.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace EmpiresVehicleAim
{
// Turret alignment thresholds (3.21a).
constexpr float kMinAimSettle = 0.4f;           // allow faster fire once turret is aligned
constexpr float kLegacyAimDelay = 1.2f;         // fallback delay when no rotatable turret exists
constexpr float kFallbackFireTimeout = 2.5f;    // escalate & release fire if turret stalls
constexpr float kMgAlignToleranceDeg = 8.0f;    // max yaw window for hitscan MG on close infantry
constexpr float kMgAlignMinToleranceDeg = 4.0f; // tightest yaw window at long infantry range (avoids weave stalls)
constexpr float kMgAlignHalfWidth = 60.0f;      // lateral half-window (HU) for distance-scaled MG yaw gate
constexpr float kCannonAlignToleranceDeg = 12.0f;

// Projectile ballistics from scripts/vehicle_weapons.txt (RE vehicle-driving.md).
constexpr float kCannonSpeed = 3300.0f;
constexpr float kCannonGravityScale = 0.5f;
constexpr float kWorldGravity = 600.0f;
constexpr float kMissileSpeed = 2300.0f;        // Standard Missile Launcher (ID 27), Dumb Missile 1 (no drop)

// Fire-group switching (3.10f).
constexpr float kFireGroupCooldown = 1.0f;
constexpr float kFireGroupSwitchGrace = 0.35f;  // hold fire while emp_change_vehicweap takes effect

inline float NormalizeAngleDeg(float deg)
{
	while (deg > 180.0f)
		deg -= 360.0f;
	while (deg < -180.0f)
		deg += 360.0f;
	return deg;
}

inline float YawErrorDeg(float currentYawDeg, float targetYawDeg)
{
	return std::fabs(NormalizeAngleDeg(currentYawDeg - targetYawDeg));
}

inline bool HasRotatableTurret(bool turretValid, float minYaw, float maxYaw)
{
	return turretValid && std::fabs(maxYaw - minYaw) > 1.0f;
}

// Distance-scaled yaw tolerance for hitscan vehicle MGs against infantry: keeps the full 8 deg
// close-range window (<= ~430 HU) while tightening to ~5.7 deg at 600 HU and 4.0 deg at >= 860 HU
// so wide turret swings do not waste rounds without stalling while weaving.
inline float MgAlignToleranceDeg(float range)
{
	if (!(range > 0.0f))
		return kMgAlignToleranceDeg;
	const float deg = std::atan2(kMgAlignHalfWidth, range) * (180.0f / 3.14159265f);
	return (std::max)(kMgAlignMinToleranceDeg, (std::min)(kMgAlignToleranceDeg, deg));
}

// Local MG muzzle offset relative to the cannon convergence reference attachment
// (CEmpTank::SetCannonAttachment 0x3e63c0: c_weapon_passenger0_type0 minus type1/forward,
// measured from models_legacy_dir.vpk). Local +right, +fwd, +up.
struct MgMuzzleOffset
{
	float right = 0.0f;
	float fwd = 0.0f;
	float up = 0.0f;
};

inline MgMuzzleOffset ChassisMgMuzzleOffset(int chassis, bool dualCannon = false)
{
	switch (chassis)
	{
	case 3:  return { 1.2f, -62.5f, 20.0f };    // NF Medium: roof MG +20 HU above cannon
	case 4:  return { -100.0f, -211.3f, -3.7f }; // NF Artillery
	case 5:  return dualCannon ? MgMuzzleOffset{ 0.0f, -50.0f, 2.5f }
		: MgMuzzleOffset{ -31.2f, -50.0f, 2.5f }; // NF Heavy: MG 31.2 HU left of cannon
	case 11: return { 30.0f, -147.5f, 0.0f };   // BE Medium: MG 30 HU right of cannon
	case 12: return { 62.5f, -54.7f, 0.6f };    // BE Artillery
	default: return {};                          // NF Light/APC, BE APC/AFV/Heavy: coaxial
	}
}

inline bool HasMgParallaxOffset(int chassis, bool dualCannon = false)
{
	const MgMuzzleOffset o = ChassisMgMuzzleOffset(chassis, dualCannon);
	return std::fabs(o.right) >= 1.0f || std::fabs(o.up) >= 2.0f;
}

// Compensates for CEmpTank::GetWeaponVectors (0x69af23): its convergence trace uses collision
// group 14, and CEmpGameRules::ShouldCollide(8, 14) == 0 ignores players, so the MG barrel
// converges on the ground/wall behind a soldier (at targetDist + behindDist) instead of on the
// soldier himself. Pass behindDist < 0 when the ray hits nothing (skyline: parallel fire).
// Returns the (right, up) shift to add to the cannon aim point so the MG ray passes through target.
inline void MgParallaxAimShift(int chassis, bool dualCannon, float targetDist, float behindDist,
	float& outRightShift, float& outUpShift)
{
	outRightShift = 0.0f;
	outUpShift = 0.0f;
	if (!(targetDist > 1.0f))
		return;
	const MgMuzzleOffset o = ChassisMgMuzzleOffset(chassis, dualCannon);
	if (std::fabs(o.right) < 1.0f && std::fabs(o.up) < 2.0f)
		return;
	float scale = 1.0f;
	if (behindDist >= 0.0f)
	{
		const float denom = targetDist + behindDist - o.fwd;
		scale = denom > 1.0f ? (behindDist / denom) : 0.0f;
		scale = (std::max)(0.0f, (std::min)(1.0f, scale));
	}
	outRightShift = -o.right * scale;
	outUpShift = -o.up * scale;
}

// Chest aim height above the player's feet (mins.z) from the bounding-box height.
// Aiming at 50% (36 HU standing) sends the cannon convergence ray (CEmpTank::GetWeaponVectors)
// through the gap between a stationary soldier's legs onto the ground behind him, shifting offset
// MGs (e.g. NF Heavy -31.2 HU) off his hitbox. ~68% (49 HU standing) hits the solid upper torso.
inline float InfantryAimHeight(float boxHeight)
{
	if (boxHeight >= 54.0f)
		return boxHeight * 0.68f;
	if (boxHeight >= 28.0f)
		return boxHeight * 0.62f;
	return (std::max)(8.0f, boxHeight * 0.5f);
}

// Vertical aim point for Empires buildings (TODO 24).
// Repair pads (emp_building_repairstation) are flat drive-on platforms (~28-36 HU above ground)
// with a tall thin crane arm on one edge: box-centre / halfway-to-roof sits ~150 HU in empty air
// above the pad centre and tank shells sail over it (playtest 20261129-160813: pad #227 end z=182).
// Other buildings keep the halfway-between-origin-and-roof floor so map refineries whose bounds
// reach deep below ground do not pull shells into the lip in front (run 125847).
inline float BuildingAimZ(const char* cls, float originZ, float minsZ, float maxsZ)
{
	const float boxMidZ = (minsZ + maxsZ) * 0.5f;
	if (cls == nullptr || std::strncmp(cls, "emp_building_", 13) != 0 || !(maxsZ > originZ))
		return boxMidZ;
	if (std::strstr(cls, "repairstation") != nullptr)
		return originZ + (std::min)(28.0f, (maxsZ - originZ) * 0.5f);
	return (std::max)(boxMidZ, originZ + (maxsZ - originZ) * 0.5f);
}

// Etappe A3 (1/2): Shared multi-point building sight & 3D aimpoint contract (playtest 20261207 Befund 2).
// Used identically by push-hold spot validation, target acquisition (inSight), fire-line checks, and
// cannon aiming so a rock/prop/wreck occluding EntityCenter never leaves a half-exposed barracks
// untargetable, nor aims shells into the occluder at a hidden EntityCenter.
struct AimPoint3D
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

struct BuildingAimObb
{
	const char* className = nullptr;
	float originX = 0.0f;
	float originY = 0.0f;
	float originZ = 0.0f;
	float pitchDeg = 0.0f;
	float yawDeg = 0.0f;
	float rollDeg = 0.0f;
	float obbMinX = 0.0f;
	float obbMinY = 0.0f;
	float obbMinZ = 0.0f;
	float obbMaxX = 0.0f;
	float obbMaxY = 0.0f;
	float obbMaxZ = 0.0f;
	AimPoint3D primaryCenter{};
	bool hasPrimaryCenter = false;
	float worldMinZ = 0.0f;
	float worldMaxZ = 0.0f;
	bool hasWorldBounds = false;
};

constexpr int kMaxBuildingAimCandidates = 10;

// Deterministic sector IDs in priority order (0 = EntityCenter always preferred when visible).
enum BuildingAimSector
{
	BUILDING_AIM_CENTER = 0,
	BUILDING_AIM_UPPER_CENTER = 1,
	BUILDING_AIM_MID_POS_X = 2,
	BUILDING_AIM_MID_NEG_X = 3,
	BUILDING_AIM_MID_POS_Y = 4,
	BUILDING_AIM_MID_NEG_Y = 5,
	BUILDING_AIM_UPPER_POS_X = 6,
	BUILDING_AIM_UPPER_NEG_X = 7,
	BUILDING_AIM_UPPER_POS_Y = 8,
	BUILDING_AIM_UPPER_NEG_Y = 9
};

struct BuildingAimCandidate
{
	AimPoint3D point{};
	int sector = BUILDING_AIM_CENTER;
};

inline bool IsMultiPointBuildingClass(const char* cls)
{
	return cls != nullptr &&
		std::strncmp(cls, "emp_building_", 13) == 0 &&
		std::strstr(cls, "physbox") == nullptr &&
		std::strstr(cls, "panel") == nullptr;
}

// Source Engine AngleMatrix local-to-world transform (pitch=Y, yaw=Z, roll=X; degrees).
inline AimPoint3D ObbLocalToWorld(const BuildingAimObb& obb, float lx, float ly, float lz)
{
	constexpr float kDegToRad = 3.14159265f / 180.0f;
	const float sp = std::sin(obb.pitchDeg * kDegToRad);
	const float cp = std::cos(obb.pitchDeg * kDegToRad);
	const float sy = std::sin(obb.yawDeg * kDegToRad);
	const float cy = std::cos(obb.yawDeg * kDegToRad);
	const float sr = std::sin(obb.rollDeg * kDegToRad);
	const float cr = std::cos(obb.rollDeg * kDegToRad);

	const float xx = cp * cy;
	const float xy = cp * sy;
	const float xz = -sp;

	const float yx = sr * sp * cy - cr * sy;
	const float yy = sr * sp * sy + cr * cy;
	const float yz = sr * cp;

	const float zx = cr * sp * cy + sr * sy;
	const float zy = cr * sp * sy - sr * cy;
	const float zz = cr * cp;

	AimPoint3D out;
	out.x = obb.originX + lx * xx + ly * yx + lz * zx;
	out.y = obb.originY + lx * xy + ly * yy + lz * zy;
	out.z = obb.originZ + lx * xz + ly * yz + lz * zz;
	return out;
}

// Generates deterministic, inward-inset hit candidates on a building's OBB so cannon shells reliably
// strike the building body instead of skimming past outer corners or sloped roof edges.
// Candidate 0 is always EntityCenter (primaryCenter) so open targets retain exact legacy aim.
inline int BuildBuildingAimCandidates(const BuildingAimObb& obb, BuildingAimCandidate* out, int maxOut)
{
	if (out == nullptr || maxOut <= 0)
		return 0;

	const bool validObb = (obb.obbMaxX > obb.obbMinX) && (obb.obbMaxY > obb.obbMinY) && (obb.obbMaxZ > obb.obbMinZ);
	const float midX = validObb ? 0.5f * (obb.obbMinX + obb.obbMaxX) : 0.0f;
	const float midY = validObb ? 0.5f * (obb.obbMinY + obb.obbMaxY) : 0.0f;
	const float halfX = validObb ? 0.5f * (obb.obbMaxX - obb.obbMinX) : 0.0f;
	const float halfY = validObb ? 0.5f * (obb.obbMaxY - obb.obbMinY) : 0.0f;

	const float wMinZ = obb.hasWorldBounds ? obb.worldMinZ : (obb.originZ + obb.obbMinZ);
	const float wMaxZ = obb.hasWorldBounds ? obb.worldMaxZ : (obb.originZ + obb.obbMaxZ);
	const float defaultAimZ = BuildingAimZ(obb.className, obb.originZ, wMinZ, wMaxZ);

	AimPoint3D centerPt = obb.primaryCenter;
	if (!obb.hasPrimaryCenter)
	{
		if (validObb)
			centerPt = ObbLocalToWorld(obb, midX, midY, defaultAimZ - obb.originZ);
		else
			centerPt = { obb.originX, obb.originY, obb.originZ + 40.0f };
	}

	int count = 0;
	auto push = [&](const AimPoint3D& pt, int sector) {
		if (count < maxOut)
		{
			out[count].point = pt;
			out[count].sector = sector;
			++count;
		}
	};

	push(centerPt, BUILDING_AIM_CENTER);
	if (!validObb)
		return count;

	// Ground-relative local Z span (handles map refineries whose foundations reach below originZ,
	// as well as world-origin brush buildings whose bounds are entirely negative).
	const float baseLocalZ = (obb.obbMinZ < 0.0f && obb.obbMaxZ > 0.0f) ? 0.0f : obb.obbMinZ;
	const float topLocalZ = obb.obbMaxZ;
	const float aboveGroundH = topLocalZ - baseLocalZ;
	float midLocalZ = (obb.hasPrimaryCenter ? centerPt.z : defaultAimZ) - obb.originZ;
	if (midLocalZ < baseLocalZ)
		midLocalZ = baseLocalZ;
	if (midLocalZ > topLocalZ)
		midLocalZ = topLocalZ;

	const bool isRepairPad = obb.className != nullptr && std::strstr(obb.className, "repairstation") != nullptr;
	bool hasUpper = false;
	float upperLocalZ = midLocalZ;
	if (!isRepairPad && aboveGroundH >= 64.0f)
	{
		const float topInset = (std::max)(24.0f, (std::min)(56.0f, aboveGroundH * 0.22f));
		upperLocalZ = topLocalZ - topInset;
		if (upperLocalZ >= midLocalZ + 20.0f && upperLocalZ <= topLocalZ - 16.0f)
			hasUpper = true;
	}

	// Pull lateral points inward by >= 40% of the half-extent and >= 48 HU from each face so
	// cannon shells hit the solid hull instead of flying past edges or doorway lips.
	constexpr float kLateralFrac = 0.60f;
	constexpr float kMinEdgeInset = 48.0f;
	constexpr float kMinLateralOffset = 40.0f;
	const float offX = (std::min)(halfX * kLateralFrac, halfX - kMinEdgeInset);
	const float offY = (std::min)(halfY * kLateralFrac, halfY - kMinEdgeInset);
	const bool hasSideX = offX >= kMinLateralOffset;
	const bool hasSideY = offY >= kMinLateralOffset;

	// Priority: upper center -> mid-height inward sides -> upper-hull inward sides.
	if (hasUpper)
		push(ObbLocalToWorld(obb, midX, midY, upperLocalZ), BUILDING_AIM_UPPER_CENTER);

	if (hasSideX)
	{
		push(ObbLocalToWorld(obb, midX + offX, midY, midLocalZ), BUILDING_AIM_MID_POS_X);
		push(ObbLocalToWorld(obb, midX - offX, midY, midLocalZ), BUILDING_AIM_MID_NEG_X);
	}
	if (hasSideY)
	{
		push(ObbLocalToWorld(obb, midX, midY + offY, midLocalZ), BUILDING_AIM_MID_POS_Y);
		push(ObbLocalToWorld(obb, midX, midY - offY, midLocalZ), BUILDING_AIM_MID_NEG_Y);
	}
	if (hasUpper && hasSideX)
	{
		push(ObbLocalToWorld(obb, midX + offX, midY, upperLocalZ), BUILDING_AIM_UPPER_POS_X);
		push(ObbLocalToWorld(obb, midX - offX, midY, upperLocalZ), BUILDING_AIM_UPPER_NEG_X);
	}
	if (hasUpper && hasSideY)
	{
		push(ObbLocalToWorld(obb, midX, midY + offY, upperLocalZ), BUILDING_AIM_UPPER_POS_Y);
		push(ObbLocalToWorld(obb, midX, midY - offY, upperLocalZ), BUILDING_AIM_UPPER_NEG_Y);
	}

	return count;
}

// Single shared building visibility & 3D aimpoint resolution contract.
// Calls sightCheck(const AimPoint3D&) in deterministic priority order (Candidate 0 = EntityCenter first).
// Returns true and writes the exact visible 3D point into outAim; returns false when all candidates are occluded.
template <typename SightCheckFn>
inline bool SelectVisibleBuildingAimPoint(const BuildingAimObb& obb, SightCheckFn&& sightCheck,
	AimPoint3D& outAim, int* outSector = nullptr)
{
	BuildingAimCandidate cands[kMaxBuildingAimCandidates];
	const int count = BuildBuildingAimCandidates(obb, cands, kMaxBuildingAimCandidates);
	for (int i = 0; i < count; ++i)
	{
		if (sightCheck(cands[i].point))
		{
			outAim = cands[i].point;
			if (outSector != nullptr)
				*outSector = cands[i].sector;
			return true;
		}
	}
	return false;
}

// Front-to-rear cannon pitch limits matching CEmpTankCannon::SetTargetRotation (0x3e6d50):
// blends front and rear limits by t = |AngleNormalize(localYaw - 90)| / 180 (0 = front, 1 = rear).
inline void BlendedPitchLimits(float localYawDeg, float minFront, float maxFront,
	float minRear, float maxRear, float& outMin, float& outMax)
{
	const float t = std::fabs(NormalizeAngleDeg(localYawDeg - 90.0f)) / 180.0f;
	outMin = minFront + t * (minRear - minFront);
	outMax = maxFront + t * (maxRear - maxFront);
}

// Long-range duels. Up to kArmourCloseFightRange the driver fights the enemy vehicle (closes in, weaves).
// Farther away only the turret engages while the driver keeps his route, and near infantry stays first.
// A vehicle that hits us from afar with its turret on us is shot back at up to kReturnFireRange.
constexpr float kArmourCloseFightRange = 3500.0f;
constexpr float kArmourFireRange = 4200.0f;
constexpr float kLongShotRange = 5500.0f;
constexpr float kReturnFireRange = 8000.0f;
constexpr float kLongShotRangeSlack = 300.0f;      // target may drift out a little between two picks
constexpr float kRecentHitSeconds = 1.5f;
constexpr float kReturnFireSeconds = 8.0f;
constexpr float kReturnFireCloseInSeconds = 6.0f;
constexpr float kShooterAimToleranceDeg = 10.0f;   // his lead on a moving target at 6000 HU is up to 7 deg
constexpr int kLongShotMinHeavyRounds = 12;        // below that keep the shells for the close fight

struct ReturnFireState
{
	int shooter = -1;
	float until = -1.0f;
	float closeUntil = -1.0f;
	float hitLogAt = -1.0f;
	float shotLogAt = -1.0f;
	bool longShot = false; // the current target is engaged from afar, the driver keeps his way

	bool Active(int entity, float now) const { return entity > 0 && entity == shooter && now < until; }
	void NoteShooter(int entity, float now)
	{
		shooter = entity;
		until = now + kReturnFireSeconds;
	}
};

inline bool WasHitRecently(float now, float lastDamageAt)
{
	return lastDamageAt > 0.0f && now >= lastDamageAt && now - lastDamageAt < kRecentHitSeconds;
}

// Which visible enemy vehicle shot at us? The one whose gun points at us best; lower wins, < 0 = not him.
inline float ShooterScore(float distance, float gunYawErrorDeg)
{
	if (distance >= kReturnFireRange || !(gunYawErrorDeg <= kShooterAimToleranceDeg))
		return -1.0f;
	return gunYawErrorDeg * 300.0f + distance * 0.25f;
}

inline float ArmourFireLimit(bool longShot, bool returnFire)
{
	if (!longShot)
		return kArmourFireRange;
	return (returnFire ? kReturnFireRange : kLongShotRange) + kLongShotRangeSlack;
}

// A shell needs 1.1 s for 3500 and 2.4 s for 8000 HU: do not waste it on a target that is long gone by then.
inline bool LongShotWorthwhile(float flightTime, float targetSpeed, bool returnFire)
{
	return flightTime * targetSpeed <= (returnFire ? 700.0f : 350.0f);
}

inline float LongShotToleranceDeg(float range)
{
	if (!(range > 0.0f))
		return 2.0f;
	return (std::max)(1.5f, std::atan2(150.0f, range) * (180.0f / 3.14159265f));
}

// Shot at from afar while standing around without a job: drive at the shooter instead of taking the hits.
inline bool ShouldCloseInOnShooter(bool returnFire, bool hasWayToGo, bool holdingFlag)
{
	return returnFire && !hasWayToGo && !holdingFlag;
}

struct TurretAlignInput
{
	bool longShot = false;       // strict yaw window, no blind fallback fire
	bool alignCheckEnabled = true;
	bool hasRotatableTurret = true;
	float turretYawDeg = 0.0f;   // turret models face local +X (runs 121856/121916)
	float wantYawDeg = 0.0f;
	float aimedForSeconds = 0.0f;
	bool infantryTarget = false;
	float targetRange = 0.0f;    // > 0 scales MG yaw tolerance with distance
};

struct TurretAlignResult
{
	bool canFire = false;
	bool fallbackEscalated = false;
	float yawErrorDeg = 0.0f;
};

// Gates vehicle firing on actual turret yaw alignment instead of a blind 1.2 s timer.
// Falls back cleanly when the chassis has no rotatable turret or after kFallbackFireTimeout.
inline TurretAlignResult TurretAlignedToFire(const TurretAlignInput& in)
{
	TurretAlignResult out;
	out.yawErrorDeg = YawErrorDeg(in.turretYawDeg, in.wantYawDeg);
	if (!in.alignCheckEnabled || !in.hasRotatableTurret)
	{
		out.canFire = in.aimedForSeconds > kLegacyAimDelay;
		return out;
	}
	if (in.aimedForSeconds <= kMinAimSettle)
		return out;
	if (in.longShot)
	{
		out.canFire = out.yawErrorDeg <= LongShotToleranceDeg(in.targetRange);
		return out;
	}
	const float tolerance = in.infantryTarget ? MgAlignToleranceDeg(in.targetRange) : kCannonAlignToleranceDeg;
	if (out.yawErrorDeg <= tolerance)
	{
		out.canFire = true;
		return out;
	}
	if (in.aimedForSeconds >= kFallbackFireTimeout)
	{
		out.canFire = true;
		out.fallbackEscalated = true;
		return out;
	}
	return out;
}

enum BallisticsMode
{
	BALLISTICS_HITSCAN = 0,
	BALLISTICS_CANNON,
	BALLISTICS_MISSILE
};

struct BallisticsResult
{
	BallisticsMode mode = BALLISTICS_HITSCAN;
	float flightTime = 0.0f;
	float gravityDropZ = 0.0f;
};

// Exact cannon ballistics from scripts/vehicle_weapons.txt (Wave 7).
inline void CannonBallisticsForWeapon(int weaponId, float& outSpeed, float& outGravityScale)
{
	switch (weaponId)
	{
	case 13: outSpeed = 3600.0f; outGravityScale = 0.15f; return; // Ranged Cannon
	case 15: outSpeed = 3000.0f; outGravityScale = 0.40f; return; // High-Explosive Cannon
	case 18: outSpeed = 3300.0f; outGravityScale = 0.30f; return; // Plasma Cannon
	case 20: outSpeed = 3800.0f; outGravityScale = 0.05f; return; // Railgun
	case 22: outSpeed = 3100.0f; outGravityScale = 0.325f; return; // Biological Cannon
	default: outSpeed = kCannonSpeed; outGravityScale = kCannonGravityScale; return; // 12 Standard Cannon
	}
}

inline float MissileSpeedForWeapon(int weaponId)
{
	switch (weaponId)
	{
	case 28: return 2800.0f; // Upgraded Missile Launcher
	case 30: return 2400.0f; // Biological Missile Launcher
	case 33: return 2100.0f; // Salvo Missile Launcher
	default: return kMissileSpeed; // 27 Std, 36 TOW, 37 Homing, 39 Salvo Homing (2300 u/s)
	}
}

// Selects hitscan (no lead) for MG vs infantry, straight missile lead when only missiles are loaded,
// and exact per-weapon speed + gravity drop for tank cannons.
inline BallisticsResult ChooseBallistics(float range, bool infantryTarget,
	bool cannonLoaded, bool missileLoaded, int cannonWeaponId = 12, int missileWeaponId = 27)
{
	BallisticsResult out;
	if (infantryTarget || !(range > 0.0f))
	{
		out.mode = BALLISTICS_HITSCAN;
		return out;
	}
	if (!cannonLoaded && missileLoaded)
	{
		out.mode = BALLISTICS_MISSILE;
		out.flightTime = range / MissileSpeedForWeapon(missileWeaponId);
		out.gravityDropZ = 0.0f;
		return out;
	}
	float speed = kCannonSpeed;
	float gravScale = kCannonGravityScale;
	CannonBallisticsForWeapon(cannonWeaponId, speed, gravScale);
	out.mode = BALLISTICS_CANNON;
	out.flightTime = range / speed;
	out.gravityDropZ = 0.5f * gravScale * kWorldGravity * out.flightTime * out.flightTime;
	return out;
}

inline void ComputeLeadAimPoint(const float targetPos[3], const float targetVel[3],
	const BallisticsResult& b, float outAim[3])
{
	outAim[0] = targetPos[0] + targetVel[0] * b.flightTime;
	outAim[1] = targetPos[1] + targetVel[1] * b.flightTime;
	outAim[2] = targetPos[2] + targetVel[2] * b.flightTime + b.gravityDropZ;
}

struct FireGroupDecision
{
	bool sendSwitch = false;
	int wantGroup = 0;               // 0-based group index (emp_change_vehicweap uses wantGroup + 1)
	bool suppressFireThisTick = false;
};

// 3.10f 1-tick fire-group switch guard:
// Group 0 (UI group 1) = cannon + missile + MG (against vehicles/buildings).
// Group 1 (UI group 2) = cannon + MG (against infantry, preserving missiles).
// Suppresses firing during the switch tick and the short grace window until ReadVehicleWeapons
// observes the new group; releases after kFireGroupSwitchGrace so a stuck/empty group cannot deadlock.
inline FireGroupDecision DecideFireGroupSwitch(bool weaponsKnown, int activeGroup, int groupCount,
	bool missilesEnabled, bool infantryTarget, float now, float lastSwitchSentAt)
{
	FireGroupDecision out;
	out.wantGroup = activeGroup;
	if (!weaponsKnown || groupCount < 2 || !missilesEnabled)
		return out;

	const int want = infantryTarget ? 1 : 0;
	out.wantGroup = want;
	if (activeGroup == want)
		return out;

	const float sinceSent = now - lastSwitchSentAt;
	if (sinceSent >= kFireGroupCooldown)
	{
		out.sendSwitch = true;
		out.suppressFireThisTick = true;
		return out;
	}
	if (sinceSent >= 0.0f && sinceSent < kFireGroupSwitchGrace)
		out.suppressFireThisTick = true;
	return out;
}

struct TurretWeaponSummary
{
	bool valid = false;
	int activeGroup = -1;
	int weaponGroupCount = 0;
	bool groupHasWeapon[6] = {};

	// Active-group button masks (caller passes IN_ATTACK / IN_ATTACK2 bit values).
	int mgPure = 0;
	int antiInfMgPure = 0; // TODO 43: pure Bullet anti-infantry MG (Std MG / .50 Cal / Chain Gun / Med Chain Gun)
	int mgMixed = 0;
	int heavyInf = 0;
	int armour = 0;
	bool activeMgLeft = false;
	bool activeCannonLoaded = false;
	bool activeMissileLoaded = false;

	// Cross-group inventory & ammo totals (across all 8 slots / 6 groups so standing in group 2
	// never hides group-1 missiles or causes spurious ammo retreats).
	bool cannonPresent = false;
	bool cannonLeft = false;
	int cannonTotal = 0;
	bool missilePresent = false;
	bool missileLeft = false;
	int missileTotal = 0;
	bool heavyPresent = false;
	bool heavyLeft = false;
	int heavyTotal = 0;
	bool anyMgLeft = false;
	bool anyAntiInfMgLeft = false;
	int activeCannonWeaponId = 12;
	int activeMissileWeaponId = 27;
};

inline bool IsMgWeaponId(int id)
{
	return id >= 0 && id <= 11;
}

inline bool IsArmourPiercingMgId(int id)
{
	return id == 1 || id == 4 || id == 5 || (id >= 8 && id <= 11);
}

inline bool IsAntiInfantryMgId(int id)
{
	return IsMgWeaponId(id) && !IsArmourPiercingMgId(id);
}

inline bool IsCannonWeaponId(int id)
{
	return id >= 12 && id <= 22;
}

inline bool IsMissileWeaponId(int id)
{
	return id >= 27 && id <= 39;
}

inline bool IsGrenadeLauncherWeaponId(int id)
{
	return id >= 40 && id <= 42;
}

// Summarizes DT_EmpTankTurret weapon arrays into active-group fire masks and cross-group ammo totals.
inline TurretWeaponSummary SummarizeTurretWeapons(const std::int32_t weapons[8],
	const std::int32_t ammo[8], const std::int32_t clips[8], const std::uint8_t modes[8],
	const std::uint8_t groups[48], int activeGroup, int attackMask = 1, int attack2Mask = 2)
{
	TurretWeaponSummary out;
	if (activeGroup < 0 || activeGroup > 5)
		return out;

	out.activeGroup = activeGroup;
	int otherMask = 0;
	int mgLoadedMask = 0;
	int antiInfMgLoadedMask = 0;

	for (int i = 0; i < 8; ++i)
	{
		const int id = weapons[i];
		if (id < 0 || id > 42)
			continue;

		bool assignedAnyGroup = false;
		for (int g = 0; g < 6; ++g)
		{
			if (groups[i * 6 + g] != 0)
			{
				assignedAnyGroup = true;
				out.groupHasWeapon[g] = true;
				if (g + 1 > out.weaponGroupCount)
					out.weaponGroupCount = g + 1;
			}
		}
		if (!assignedAnyGroup)
			continue;

		const int a = (std::max)(0, static_cast<int>(ammo[i]));
		const int c = (std::max)(0, static_cast<int>(clips[i]));
		const bool loaded = a > 0;
		const bool hasLeft = a > 0 || c > 0;

		// Cross-group totals (independent of activeGroup).
		if (IsMgWeaponId(id))
		{
			if (hasLeft)
			{
				out.anyMgLeft = true;
				if (IsAntiInfantryMgId(id))
					out.anyAntiInfMgLeft = true;
			}
		}
		else if (IsCannonWeaponId(id))
		{
			out.cannonPresent = true;
			out.cannonTotal += a + c;
			if (hasLeft)
				out.cannonLeft = true;
		}
		else if (IsMissileWeaponId(id))
		{
			out.missilePresent = true;
			out.missileTotal += a + c;
			if (hasLeft)
				out.missileLeft = true;
		}

		// Active-group fire masks.
		if (groups[i * 6 + activeGroup] == 0)
			continue;

		const int button = modes[i] != 0 ? attackMask : attack2Mask;
		if (IsMgWeaponId(id))
		{
			if (loaded)
			{
				mgLoadedMask |= button;
				if (IsAntiInfantryMgId(id))
					antiInfMgLoadedMask |= button;
			}
			if (hasLeft)
				out.activeMgLeft = true;
		}
		else if (hasLeft)
		{
			otherMask |= button; // an empty missile pod must not block the MG on its button
		}

		if (loaded && IsCannonWeaponId(id))
		{
			out.activeCannonLoaded = true;
			out.activeCannonWeaponId = id;
		}
		if (loaded && IsMissileWeaponId(id))
		{
			out.activeMissileLoaded = true;
			out.activeMissileWeaponId = id;
		}
		if (loaded && (IsCannonWeaponId(id) || IsGrenadeLauncherWeaponId(id)))
			out.heavyInf |= button;
		if (loaded && (IsCannonWeaponId(id) || IsMissileWeaponId(id) || IsArmourPiercingMgId(id)))
			out.armour |= button;
	}

	out.mgPure = mgLoadedMask & ~otherMask;
	out.antiInfMgPure = antiInfMgLoadedMask & ~otherMask;
	out.mgMixed = mgLoadedMask & otherMask;
	out.heavyPresent = out.cannonPresent || out.missilePresent;
	out.heavyLeft = out.cannonLeft || out.missileLeft;
	out.heavyTotal = out.cannonTotal + out.missileTotal;
	out.valid = true;
	return out;
}

inline bool ShouldRetreatForLoadoutOrAmmo(const TurretWeaponSummary& s)
{
	return s.valid && (s.mgMixed != 0 || (s.heavyPresent && !s.heavyLeft));
}

// TODO 23: True when the turret can damage armoured targets (vehicles/buildings) right now
// or still carries heavy ammo in another weapon group. Unknown weapons fall back to true.
inline bool CanDamageArmour(bool weaponsKnown, int activeArmourMask, bool heavyLeft)
{
	if (!weaponsKnown)
		return true;
	return activeArmourMask != 0 || heavyLeft;
}

// TODO 43: Infantry target scoring with target-finish hysteresis so tanks finish low-HP soldiers
// (2-5 HP) instead of hopping between targets in 0.2-0.4 s bursts. Lower score is better.
inline float ScoreInfantryTargetForVehicle(float dist, bool isCurrentTarget, int targetHp, int targetMaxHp)
{
	float score = dist;
	if (isCurrentTarget)
		score -= 450.0f;
	if (targetHp > 0 && targetMaxHp > 0 && targetHp < targetMaxHp)
	{
		const float missingFrac = static_cast<float>(targetMaxHp - targetHp) / static_cast<float>(targetMaxHp);
		score -= 350.0f * missingFrac;
	}
	return score;
}

// TODO 43: Select the best weapon button against an infantry target.
// - True anti-infantry Bullet MG (Std MG, .50 Cal, Chain Gun, Med Chain Gun) is always preferred.
// - If the vehicle has NO anti-infantry MG left (e.g. human-built tank with Plasma HMG / DU MG
//   only, or anti-infantry MG empty), use loaded Cannon/HE splash at safe standoff (220..1800 HU)
//   rather than tickling infantry for 4-5 dmg with an anti-armor MG.
inline int SelectInfantryWeaponButton(bool weaponsKnown, int antiInfMgPure, int mgPure, int mgMixed,
	bool mgLeft, bool anyAntiInfMgLeft, int heavyInf, float distance, float mgRange,
	int fallbackAttackButton, const char*& outWhy)
{
	if (!weaponsKnown)
	{
		if (distance < mgRange + 200.0f)
		{
			outWhy = "fallback";
			return fallbackAttackButton;
		}
		outWhy = "out-of-range";
		return 0;
	}
	if (antiInfMgPure != 0 && distance < mgRange + 200.0f)
	{
		outWhy = "mg";
		return antiInfMgPure;
	}
	if (!anyAntiInfMgLeft)
	{
		if (heavyInf != 0 && distance >= 220.0f && distance < 1800.0f)
		{
			outWhy = "cannon-inf";
			return heavyInf;
		}
		if (mgPure != 0 && distance < mgRange + 200.0f)
		{
			outWhy = "mg-ap-fallback";
			return mgPure;
		}
	}
	if (mgMixed != 0)
		outWhy = "mg-mixed";
	else
		outWhy = mgLeft ? "mg-reloading" : "no-weapon";
	return 0;
}

// TODO 58: True when the vehicle should scan & acquire enemy infantry in combat targeting.
// Cross-group check (`anyMgLeft || anyAntiInfMgLeft`) fixes the 2+2 fire-group deadlock where
// missile-equipped tanks spawn in Group 1 (`activeMgLeft == false`) while their MG sits in
// Group 2 (`anyAntiInfMgLeft == true`), previously skipping the infantry loop entirely.
inline bool CanTargetInfantryFromVehicle(bool weaponsKnown, bool activeMgLeft, bool anyMgLeft,
	bool anyAntiInfMgLeft, bool heavyLeft, bool armed, bool billNye, bool runOverEnabled,
	bool isCommanderCv = false)
{
	if (billNye || !weaponsKnown)
		return true;
	if (activeMgLeft || anyMgLeft || anyAntiInfMgLeft)
		return true;
	if (armed && !anyAntiInfMgLeft && heavyLeft)
		return true;
	if (runOverEnabled && !isCommanderCv)
		return true;
	return false;
}

// TODO 58: Decide whether an armed vehicle should immediately switch to running over an infantry
// target (e.g. at a flag) instead of sitting idle:
// - Existing triggers: 2 s of ineffective fire (`noDamage`) or target below cannon pitch (`belowGun`).
// - New trigger: tank has no anti-infantry MG left and target is either inside cannon self-splash
//   dead-zone (< 260 HU) or tank has no cannon/HE splash weapon left at close range (< 700 HU).
inline bool ShouldRunOverInfantryNow(bool noDamage, bool belowGun, bool weaponsKnown,
	bool anyAntiInfMgLeft, bool heavyLeft, float distanceHU)
{
	if (noDamage || belowGun)
		return true;
	if (weaponsKnown && !anyAntiInfMgLeft)
	{
		if (distanceHU < 260.0f)
			return true;
		if (!heavyLeft && distanceHU < 700.0f)
			return true;
	}
	return false;
}

// TODO 59 (user 10.12.): Unmanned enemy vehicles (0 living occupants across all seats, incl. APCs)
// are ignored by default and ONLY targeted when they are explicitly ordered by a human commander
// or physically blocking our vehicle / active route / base entrance.
inline bool ShouldTargetUnmannedEnemyVehicle(bool isEnemyCv, bool hasLivingOccupant,
	bool explicitHumanAttackOrder, bool blockingOwnProgress, bool blockingOwnEntrance,
	bool blockingActiveRoute)
{
	if (isEnemyCv || hasLivingOccupant)
		return true;
	return explicitHumanAttackOrder || blockingOwnProgress || blockingOwnEntrance || blockingActiveRoute;
}

// Wave 3 (Task 5): Human-like vehicle aim error using the bell-curve / settle helpers from
// bot_empires_combat_aim.h. Larger on target switch, own/target movement, and distance; settles
// while tracking; completely disabled when errorScale <= 0 or against stationary buildings so
// K4 structure destruction stays exact.
struct VehicleAimErrorInput
{
	float errorScale = 1.0f;
	bool stationaryBuilding = false;
	bool infantryTarget = false;
	float range = 0.0f;
	float timeOnTarget = 0.0f;
	float ownSpeed = 0.0f;
	float targetSpeed = 0.0f;
	float aimSkill = 0.75f;
	float bellYaw = 0.0f;   // EmpiresCombatAim::BellNoise in [-1, 1]
	float bellPitch = 0.0f; // EmpiresCombatAim::BellNoise in [-1, 1]
};

struct VehicleAimErrorOffset
{
	float rightOffset = 0.0f;
	float upOffset = 0.0f;
};

inline VehicleAimErrorOffset ComputeVehicleAimError(const VehicleAimErrorInput& in)
{
	VehicleAimErrorOffset out;
	if (!(in.errorScale > 0.0f) || in.stationaryBuilding || !(in.range > 1.0f))
		return out;

	const float settle = EmpiresCombatAim::SettleFactor(in.timeOnTarget);
	const float baseDeg = EmpiresCombatAim::BaseErrorDegrees(in.aimSkill, settle, false);
	const float baseLinear = EmpiresCombatAim::BaseErrorLinear(baseDeg, in.range);

	const float ownSpd = in.ownSpeed > 0.0f ? in.ownSpeed : 0.0f;
	const float tgtSpd = in.targetSpeed > 0.0f ? in.targetSpeed : 0.0f;
	const float relSpeed = (std::min)(2.5f, (tgtSpd + 0.5f * ownSpd) / 300.0f);
	const float distFactor = (std::min)(1.5f, in.range / 700.0f);
	const float halfSize = in.infantryTarget ? 22.0f : 38.0f;

	const float moveYaw = EmpiresCombatAim::MovementError(in.bellYaw, relSpeed, distFactor, halfSize);
	const float moveUp = EmpiresCombatAim::MovementError(in.bellPitch, relSpeed * 0.6f, distFactor, halfSize * 0.65f);

	const float maxRight = (in.infantryTarget ? 55.0f : 85.0f) * in.errorScale;
	const float maxUp = (in.infantryTarget ? 28.0f : 45.0f) * in.errorScale;
	const float rawRight = (in.bellYaw * baseLinear + moveYaw) * in.errorScale;
	const float rawUp = (in.bellPitch * baseLinear * 0.6f + moveUp) * in.errorScale;

	out.rightOffset = (std::max)(-maxRight, (std::min)(maxRight, rawRight));
	out.upOffset = (std::max)(-maxUp, (std::min)(maxUp, rawUp));
	return out;
}

// Wave 3 (Task 5): Building/turret no-damage guard (e.g. shells blocked by fences, railings or
// unseen world lips). Returns 0 = keep firing, 1 = reposition/flank, 2 = temporarily skip target.
// Suppressed whenever active enemy repair is detected or HP actually dropped.
inline int EvaluateStructureNoDamage(float firedSeconds, int hpStart, int hpNow,
	bool activeEnemyRepair, int currentStage)
{
	if (activeEnemyRepair || hpStart <= 0 || hpNow < hpStart)
		return 0;
	if (currentStage == 0 && firedSeconds >= 4.0f)
		return 1;
	if (currentStage == 1 && firedSeconds >= 8.0f)
		return 2;
	return 0;
}

// Playtest 06.12. (162152): When no enemy forward building has been spotted yet, the nearest known
// enemy building is in the enemy main base (e.g. Crossroads BE barracks y=13024), so staging 2500 HU
// before it drove a lone Spawn APC deep inside the enemy base. Clamp enemy-building APC anchors back
// toward midfield unless friendly units/buildings are actively besieging near the enemy CV.
inline bool ClampApcEnemyAnchor2D(float ownCvX, float ownCvY, float enemyCvX, float enemyCvY,
	float frontX, float frontY, bool friendlySiegeNearEnemyCv, float& outX, float& outY)
{
	outX = frontX;
	outY = frontY;
	if (friendlySiegeNearEnemyCv)
		return false;
	const float dx = enemyCvX - ownCvX;
	const float dy = enemyCvY - ownCvY;
	const float span = std::sqrt(dx * dx + dy * dy);
	if (span < 3000.0f)
		return false;
	const float ax = dx / span;
	const float ay = dy / span;
	const float relX = frontX - ownCvX;
	const float relY = frontY - ownCvY;
	const float frac = (relX * ax + relY * ay) / span;
	const float lat = relX * (-ay) + relY * ax;
	const float toEnemyCv = std::sqrt((frontX - enemyCvX) * (frontX - enemyCvX) +
		(frontY - enemyCvY) * (frontY - enemyCvY));
	const float minEnemyCvDist = (std::min)(5500.0f, span * 0.30f);
	if (frac <= 0.72f && toEnemyCv >= minEnemyCvDist)
		return false;
	const float clampedFrac = frac >= 0.85f ? 0.50f : 0.55f;
	const float maxLat = span * 0.40f;
	const float clampedLat = (std::max)(-maxLat, (std::min)(maxLat, lat * 0.5f));
	outX = ownCvX + ax * (span * clampedFrac) + (-ay) * clampedLat;
	outY = ownCvY + ay * (span * clampedFrac) + ax * clampedLat;
	return true;
}

inline bool ApcSpotTooCloseToEnemyBase2D(float ownCvX, float ownCvY, float enemyCvX, float enemyCvY,
	float spotX, float spotY, bool friendlySiegeNearEnemyCv)
{
	if (friendlySiegeNearEnemyCv)
		return false;
	const float dx = enemyCvX - ownCvX;
	const float dy = enemyCvY - ownCvY;
	const float span = std::sqrt(dx * dx + dy * dy);
	if (span < 3000.0f)
		return false;
	const float toEnemyCv = std::sqrt((spotX - enemyCvX) * (spotX - enemyCvX) +
		(spotY - enemyCvY) * (spotY - enemyCvY));
	const float minDist = (std::min)(4500.0f, span * 0.28f);
	return toEnemyCv < minDist;
}

// TODO 8.4 (AP 5): Spawn APC cover-park clearance and sightline constants.
// Replaces the 440x440x320 debug-drop skybox (VehicleSpotFree) which rejected 20/21 valid
// cover spots behind buildings/walls/ridges on emp_crossroads under fair_intel 1.
constexpr float kApcParkClearanceHeight = 110.0f;
constexpr float kApcParkTraceLift = 28.0f;
constexpr float kApcCoverLowSightZ = 64.0f;
constexpr float kApcCoverHighSightZ = 96.0f;
constexpr float kApcCoverHullTopZ = 72.0f;

inline float ApcParkClearanceHalf(float vehicleWidth)
{
	return (std::max)(80.0f, (std::min)(140.0f, vehicleWidth * 0.5f + 12.0f));
}

// TODO 8.4 / 5.14a: Spawn-APC cover-park refresh, clamp-log debounce, and search rings/staging offsets.
constexpr float kApcCoverRadii[4] = {1600.0f, 1200.0f, 2000.0f, 2400.0f};
constexpr float kApcStagingAngles[5] = {25.0f, -25.0f, 45.0f, -45.0f, 0.0f};

// Do not re-run 27+ navmesh/A* queries every 5 s while already holding a valid, non-exposed cover spot
// for the same anchor (Coast 20261209-141151: userid=6 re-searched 25x in a row and flickered spots).
inline bool ShouldRefreshApcCoverPark(bool hasValidSpot, bool anchorChanged, float now, float nextParkSearch)
{
	if (anchorChanged)
		return true;
	if (hasValidSpot)
		return false;
	return now >= nextParkSearch;
}

// Debounce apc-cover-park clamp-enemy-base diagnostic logging (156x spam in Coast 20261209-141151).
inline bool ShouldLogApcAnchorClamp(bool hasPrevClamp, float prevX, float prevY,
	float curX, float curY, float now, float lastLogAt)
{
	if (!hasPrevClamp || now < lastLogAt || now - lastLogAt >= 30.0f)
		return true;
	const float dx = curX - prevX;
	const float dy = curY - prevY;
	return (dx * dx + dy * dy) > 50.0f * 50.0f;
}

// TODO 68: Armed vehicle anti-infantry acquisition range & vertical slope tolerance so tanks
// shelling a refinery/building on a hillside (1250..1650 HU or dz 160..450 HU) prioritize
// visible enemy infantry standing beside it instead of ignoring them for the building.
constexpr float kVehicleMgInfantryAcquireRange = 1650.0f;
constexpr float kVehicleInfantryMaxDeltaZArmed = 450.0f;
constexpr float kVehicleInfantryMaxDeltaZRunOver = 160.0f;

inline void VehicleInfantryScanLimits(bool hasAnyMg, bool allowCannonInf,
	float& outMaxRange, float& outMaxDz)
{
	if (hasAnyMg || allowCannonInf)
	{
		outMaxRange = kVehicleMgInfantryAcquireRange;
		outMaxDz = kVehicleInfantryMaxDeltaZArmed;
		return;
	}
	outMaxRange = 900.0f;
	outMaxDz = kVehicleInfantryMaxDeltaZRunOver;
}

// TODO 69: Classify an active heavy-weapon reload (clip=0, reserve>0 -> heavyLeft=true) as
// "reloading" instead of logging a false "no-armour-weapon" audit FAIL.
inline int SelectArmourWeaponButton(int activeArmourMask, bool heavyLeft, float distance,
	const char*& outWhy, float maxRange = kArmourFireRange)
{
	if (distance >= maxRange)
	{
		outWhy = "too-far";
		return 0;
	}
	if (activeArmourMask != 0)
	{
		outWhy = "armour";
		return activeArmourMask;
	}
	outWhy = heavyLeft ? "reloading" : "no-armour-weapon";
	return 0;
}

// TODO 74 (Wave 3A): Tank target-priority bonus for upgraded enemy MG turrets (which shred
// friendly infantry at 3000-4000 HU while dealing 0 damage to tanks) and enemy ML turrets.
// Lower score wins (added to 2D distance). Still runs after enemy armour and close infantry.
inline float BuildingTargetScoreOffset(const char* cls, int turretLevel, bool isOrdered,
	bool isCv, bool isTeamThreatTurret)
{
	if (isOrdered)
		return -2000.0f;
	if (isCv)
		return 0.0f;
	if (cls != nullptr && std::strncmp(cls, "emp_building_", 13) == 0)
	{
		if (std::strstr(cls, "mlturret") != nullptr)
		{
			if (turretLevel >= 3)
				return -1000.0f;
			if (turretLevel == 2)
				return -600.0f;
			return -250.0f;
		}
		if (std::strstr(cls, "mgturret") != nullptr)
		{
			if (turretLevel >= 3)
				return isTeamThreatTurret ? -1100.0f : -850.0f;
			if (turretLevel == 2)
				return isTeamThreatTurret ? -650.0f : -450.0f;
			return isTeamThreatTurret ? -200.0f : 350.0f;
		}
	}
	return 500.0f;
}

// Strategic step-4 Push eligibility for armed combat tanks against known upgraded enemy MG turrets
// suppressing friendly infantry (Spawn-APCs and vehicles without armour ammo are excluded).
inline bool ShouldTankPushEnemyMgTurret(int turretLevel, float dist2d, bool isTeamThreatTurret,
	bool isSpawnApc, bool canDamageArmour, float& outScoreBonus)
{
	outScoreBonus = 0.0f;
	if (isSpawnApc || !canDamageArmour || dist2d < 0.0f)
		return false;
	if (turretLevel >= 3)
	{
		if (dist2d > 5500.0f)
			return false;
		outScoreBonus = isTeamThreatTurret ? 1400.0f : 1000.0f;
		return true;
	}
	if (turretLevel == 2)
	{
		if (dist2d > 4500.0f)
			return false;
		outScoreBonus = isTeamThreatTurret ? 950.0f : 600.0f;
		return true;
	}
	if (isTeamThreatTurret && dist2d <= 3200.0f)
	{
		outScoreBonus = 400.0f;
		return true;
	}
	return false;
}
} // namespace EmpiresVehicleAim

#endif
