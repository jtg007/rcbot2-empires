#ifndef __BOT_EMPIRES_FIRE_LINE_H__
#define __BOT_EMPIRES_FIRE_LINE_H__

#include <cstring>

// SDK-free sight vs. fire-line contract for Empires infantry & projectiles.
//
// Binary & BSP ground truth (verified against server_srv.so & emp_streetsoffire.bsp):
// - Sector C3 metal grates/fences (METAL/METALGRATE001A, brushes b#5900..6380) carry
//   contents = 0x18000008 (CONTENTS_GRATE | CONTENTS_TRANSLUCENT | CONTENTS_DETAIL).
// - Bot player visibility (CBotGlobals::isVisibleHitAllExceptPlayer) traces with
//   MASK_SHOT | MASK_VISIBLE (0x46006083), which excludes CONTENTS_GRATE -> bots
//   retain visual awareness through transparent metal grates/fences.
// - Empires CEmpBaseCombatCharacter::FireBullet (0x38832d) traces with 0x4600400b
//   (MASK_SHOT | CONTENTS_GRATE) with no pass-through loop -> grates block bullets.
// - CEmpShell (0x3aafc0) & CEmpBaseMissile (0x615110) use 0x42c0608b (includes
//   CONTENTS_GRATE), and thrown grenades use VPhysics solid collision (MASK_SOLID =
//   0x200400b, includes CONTENTS_GRATE) -> grates also block shells, RPGs & grenades.
//
// Separating visual awareness from weapon delivery fire-line keeps enemies visible
// for spotting, cover, and tactical tracking while preventing bots from emptying
// magazines or throwing grenades into bullet-/projectile-blocking grates.

namespace EmpiresFireLine
{

constexpr unsigned kContentsSolid = 0x1u;
constexpr unsigned kContentsWindow = 0x2u;
constexpr unsigned kContentsGrate = 0x8u;
constexpr unsigned kContentsBlockLos = 0x40u;
constexpr unsigned kContentsOpaque = 0x80u;
constexpr unsigned kContentsIgnoreNodrawOpaque = 0x2000u;
constexpr unsigned kContentsMoveable = 0x4000u;
constexpr unsigned kContentsMonster = 0x2000000u;
constexpr unsigned kContentsDebris = 0x4000000u;
constexpr unsigned kContentsDetail = 0x8000000u;
constexpr unsigned kContentsTranslucent = 0x10000000u;
constexpr unsigned kContentsHitbox = 0x40000000u;

// Standard Source MASK_SHOT (excludes CONTENTS_GRATE).
constexpr unsigned kMaskShotNoGrate =
	kContentsSolid | kContentsMoveable | kContentsMonster |
	kContentsWindow | kContentsDebris | kContentsHitbox; // 0x46004003

// Optical player-visibility mask used by CBot::FVisible (excludes CONTENTS_GRATE).
constexpr unsigned kMaskSight =
	kMaskShotNoGrate | kContentsOpaque | kContentsIgnoreNodrawOpaque; // 0x46006083

// Exact Empires bullet trace mask (CEmpBaseCombatCharacter::FireBullet @ 0x38832d).
constexpr unsigned kMaskEmpiresBullet = kMaskShotNoGrate | kContentsGrate; // 0x4600400b

// Exact Empires shell / missile solid mask (CEmpShell / CEmpBaseMissile).
constexpr unsigned kMaskEmpiresProjectile = 0x42c0608bu;

// Exact Source MASK_SOLID used by VPhysics thrown grenades (includes CONTENTS_GRATE).
constexpr unsigned kMaskEmpiresGrenade =
	kContentsSolid | kContentsMoveable | kContentsWindow |
	kContentsMonster | kContentsGrate; // 0x200400b

// Exact BSP contents of emp_streetsoffire.bsp Sector C3 METAL/METALGRATE001A brushes.
constexpr unsigned kEmpStreetsoffireC3GrateContents =
	kContentsGrate | kContentsDetail | kContentsTranslucent; // 0x18000008

constexpr float kClearFractionMin = 0.97f;
constexpr float kFireLineCacheTtlSec = 0.10f;
constexpr float kGrateStandoffBreakSec = 2.0f;

enum class DeliveryMode
{
	HITSCAN_BULLET = 0,
	EXPLOSIVE_PROJECTILE = 1,
	THROWN_GRENADE = 2,
	MELEE = 3
};

enum class FireLineVerdict
{
	CLEAR = 0,
	BLOCKED_BY_GRATE = 1,
	BLOCKED_BY_SOLID = 2,
	BLOCKED_START_SOLID = 3
};

struct LineTraceSample
{
	bool startSolid = false;
	bool allSolid = false;
	bool hitTarget = false;
	float fraction = 1.0f;
	unsigned hitContents = 0u;
};

inline DeliveryMode ClassifyWeaponDelivery(bool isMelee, bool isExplosive, bool isGrenade)
{
	if (isMelee)
		return DeliveryMode::MELEE;
	if (isGrenade)
		return DeliveryMode::THROWN_GRENADE;
	if (isExplosive)
		return DeliveryMode::EXPLOSIVE_PROJECTILE;
	return DeliveryMode::HITSCAN_BULLET;
}

inline unsigned TraceMaskForDelivery(DeliveryMode mode)
{
	switch (mode)
	{
	case DeliveryMode::EXPLOSIVE_PROJECTILE:
		return kMaskEmpiresProjectile;
	case DeliveryMode::THROWN_GRENADE:
		return kMaskEmpiresGrenade;
	case DeliveryMode::HITSCAN_BULLET:
	case DeliveryMode::MELEE:
	default:
		return kMaskEmpiresBullet;
	}
}

// True when a brush with the given BSP contents does NOT block visual perception.
inline bool ContentsAllowOpticalSight(unsigned contents)
{
	return (contents & kMaskSight) == 0u;
}

// True when a brush with the given BSP contents blocks the weapon's real delivery path.
inline bool ContentsBlockDelivery(unsigned contents, DeliveryMode mode)
{
	return (contents & TraceMaskForDelivery(mode)) != 0u;
}

// True for see-through barriers (e.g. C3 METAL/METALGRATE001A) where the bot should
// keep visual awareness of the enemy behind it, yet MUST NOT fire through it.
inline bool IsOpticalSightOnlyBarrier(unsigned contents, DeliveryMode mode)
{
	return ContentsAllowOpticalSight(contents) && ContentsBlockDelivery(contents, mode);
}

// Entities that are non-solid volumes or pass-through zones for weapon traces (TODO 50):
// Maps such as emp_rainbowroad_b4 cover the road with emp_eng_restrict, emp_comm_restrict,
// and trigger_push brushes; hitting them in a fire-line TraceRay yields false startsolid=1
// and blocks all infantry shooting. Bullets/rockets/grenades pass freely through these.
inline bool ShouldIgnoreEntityClassForFireLine(const char* className)
{
	if (className == nullptr || className[0] == '\0')
		return false;
	if (std::strstr(className, "_physbox") != nullptr)
		return true;
	if (std::strncmp(className, "trigger_", 8) == 0)
		return true;
	if (std::strcmp(className, "emp_eng_restrict") == 0 ||
		std::strcmp(className, "emp_comm_restrict") == 0 ||
		std::strcmp(className, "emp_resource_point") == 0 ||
		std::strcmp(className, "emp_cap_point") == 0 ||
		std::strcmp(className, "emp_nf_ammo_crate") == 0 ||
		std::strcmp(className, "emp_imp_ammo_crate") == 0)
	{
		return true;
	}
	return false;
}

// Non-visual, pass-through collision volumes in Empires that must NEVER occlude optical
// player sight traces (CBot::FVisible -> CBotGlobals::isVisibleHitAllExceptPlayer /
// isShotVisible / quickTraceline):
// - CEmpBuildingVehiclePhysbox ("emp_building_vehicle_physbox", Spawn @ 0x619640) sets
//   SOLID_VPHYSICS + EF_NODRAW + CollisionGroup=12 with NO FSOLID_NOT_SOLID and fills
//   the hollow interior of Barracks and Vehicle Factories.
// - CEmpCommRestrict (@ 0x625d40) and CEmpEngRestrict (@ 0x636a20) set SOLID_VPHYSICS
//   without FSOLID_NOT_SOLID (e.g. emp_canyon comm_restrict, emp_rainbowroad restrict).
// Unlike ShouldIgnoreEntityClassForFireLine, generic map func_physbox props still block
// optical sight so bots do not see through solid map physics doors/walls.
inline bool ShouldIgnoreEntityClassForOpticalSight(const char* className)
{
	if (className == nullptr || className[0] == '\0')
		return false;
	if (std::strncmp(className, "emp_building_", 13) == 0 &&
		std::strstr(className, "physbox") != nullptr)
		return true;
	if (std::strncmp(className, "trigger_", 8) == 0)
		return true;
	if (std::strcmp(className, "emp_eng_restrict") == 0 ||
		std::strcmp(className, "emp_comm_restrict") == 0 ||
		std::strcmp(className, "emp_resource_point") == 0 ||
		std::strcmp(className, "emp_cap_point") == 0 ||
		std::strcmp(className, "emp_nf_ammo_crate") == 0 ||
		std::strcmp(className, "emp_imp_ammo_crate") == 0 ||
		std::strcmp(className, "emp_nf_health_crate") == 0 ||
		std::strcmp(className, "emp_imp_health_crate") == 0)
	{
		return true;
	}
	return false;
}

inline FireLineVerdict EvaluateSample(const LineTraceSample& sample)
{
	if (sample.startSolid || sample.allSolid)
		return FireLineVerdict::BLOCKED_START_SOLID;
	if (sample.hitTarget || sample.fraction >= kClearFractionMin)
		return FireLineVerdict::CLEAR;
	if ((sample.hitContents & kContentsGrate) != 0u &&
		(sample.hitContents & kContentsSolid) == 0u)
	{
		return FireLineVerdict::BLOCKED_BY_GRATE;
	}
	return FireLineVerdict::BLOCKED_BY_SOLID;
}

// Evaluates up to N aim-height samples on a target (e.g., chest, head, lower torso).
// If ANY sample has a clear shot (such as an enemy standing behind a waist-high
// 44 HU metal railing whose head/upper chest clears the top), returns CLEAR.
// Otherwise returns BLOCKED_BY_GRATE if any sample hit a grate, else the first block.
inline FireLineVerdict EvaluateMultiPoint(const LineTraceSample* samples, int count)
{
	if (samples == nullptr || count <= 0)
		return FireLineVerdict::BLOCKED_BY_SOLID;

	bool sawGrate = false;
	FireLineVerdict firstBlock = FireLineVerdict::BLOCKED_BY_SOLID;
	bool hasBlock = false;
	for (int i = 0; i < count; ++i)
	{
		const FireLineVerdict v = EvaluateSample(samples[i]);
		if (v == FireLineVerdict::CLEAR)
			return FireLineVerdict::CLEAR;
		if (!hasBlock)
		{
			firstBlock = v;
			hasBlock = true;
		}
		if (v == FireLineVerdict::BLOCKED_BY_GRATE)
			sawGrate = true;
	}
	return sawGrate ? FireLineVerdict::BLOCKED_BY_GRATE : firstBlock;
}

inline const char* VerdictReason(FireLineVerdict verdict)
{
	switch (verdict)
	{
	case FireLineVerdict::CLEAR:
		return "clear";
	case FireLineVerdict::BLOCKED_BY_GRATE:
		return "grate-blocked";
	case FireLineVerdict::BLOCKED_START_SOLID:
		return "start-solid";
	case FireLineVerdict::BLOCKED_BY_SOLID:
	default:
		return "fireline-blocked";
	}
}

// After holding fire on a visually seen enemy behind a grate/barrier for this long,
// break the skirmish standoff so NavMesh pathing routes around the obstacle.
inline bool ShouldBreakGrateStandoff(float blockedElapsedSec)
{
	return blockedElapsedSec >= kGrateStandoffBreakSec;
}

// Target vertical probe offsets above target origin (feet) for standing vs ducking players.
inline void PlayerProbeOffsets(bool targetDucking, float outZ[3])
{
	if (targetDucking)
	{
		outZ[0] = 28.0f; // chest
		outZ[1] = 42.0f; // head
		outZ[2] = 16.0f; // lower torso
	}
	else
	{
		outZ[0] = 38.0f; // chest
		outZ[1] = 60.0f; // head (clears 44 HU waist-high railings like C3 b#6076)
		outZ[2] = 22.0f; // lower torso
	}
}

} // namespace EmpiresFireLine

#endif // __BOT_EMPIRES_FIRE_LINE_H__
