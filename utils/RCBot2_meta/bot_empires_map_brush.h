// Etappe B3: SDK-free contract for objective emp_eng_map_brush target building
// (e.g. emp_mvalley dam ramps, emp_slaughtered bridge & tower stairs/legs, as_escort bridges/pad,
// emp_isle / emp_dmz destroyed bridges/catwalks) without distracting base engineers onto optional
// ground-supported base gate ramps (emp_crossroads nf_ramp* / imp_gate_ramp*).
// Unit-tested offline via scripts/run_map_brush_tests.sh.
#ifndef BOT_EMPIRES_MAP_BRUSH_H
#define BOT_EMPIRES_MAP_BRUSH_H

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace EmpiresMapBrush
{

constexpr float kRouteUnlockMaxDist = 5500.0f;
constexpr float kCaptureObjectiveMaxDist = 3500.0f;
constexpr float kDamagedRouteRepairMaxDist = 1400.0f;
constexpr float kOpeningOpportunisticDist = 1400.0f;
constexpr float kCaptureObjectiveRadius = 900.0f;
constexpr float kBaseGateProximityRadius = 420.0f;
constexpr float kFailureCooldownSec = 45.0f;

enum class MapBrushRole : int
{
	None = 0,
	RouteUnlock = 1,        // unbuilt brush blocking unsupported nav areas (dam ramps, bridges, stairs)
	CaptureObjective = 2,   // objective structure near a capture point or named bridge/stairs/repairpad
	DamagedRouteRepair = 3, // already-built objective bridge/ramp/stairs damaged below 75% HP
	OptionalTactical = 4    // ground-supported optional ramps/walls/roofs (built on human order only)
};

struct Point3D
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

struct MapBrushDescriptor
{
	int entIndex = 0;
	int team = -1; // 0 = neutral (initialOwner=1), 2 = NF, 3 = BE
	int health = 0;
	int maxHealth = 0;
	bool isMapBrush = false;
	bool fullyBuilt = false;
	bool solid = false;
	bool notSolid = false;
	bool noDraw = false;
	bool unbuiltBlocksNav = false; // BlockUnsupportedBrushEdges blocked >= 1 nav link over this brush
	bool nearCapturePoint = false; // within kCaptureObjectiveRadius of an emp_cap_point
	bool nearBaseGate = false;     // within kBaseGateProximityRadius of a movable gate
	const char* targetName = nullptr;
	float minsX = 0.0f, minsY = 0.0f, minsZ = 0.0f;
	float maxsX = 0.0f, maxsY = 0.0f, maxsZ = 0.0f;
};

struct MapBrushCandidate
{
	MapBrushDescriptor desc;
	int activeBuilders = 0;
	bool onCooldown = false;
	bool enemyVehicleBlocked = false;
	bool navReachable = true;
};

struct AutonomousSelectionContext
{
	int botTeam = 0;
	float botX = 0.0f;
	float botY = 0.0f;
	float botZ = 0.0f;
	bool hasLivingCv = false;
	bool baseOpeningReady = true;
	bool baseAlertActive = false;
};

struct SelectionResult
{
	int chosenIndex = -1; // index into input candidates array, or -1 if none
	MapBrushRole role = MapBrushRole::None;
	float dist2D = 0.0f;
	float score = 0.0f;
};

inline float ClampCoord(const float v, const float lo, const float hi)
{
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

inline Point3D ClosestPointOnAabb3D(
	const float minsX, const float minsY, const float minsZ,
	const float maxsX, const float maxsY, const float maxsZ,
	const float px, const float py, const float pz)
{
	return {
		ClampCoord(px, minsX, maxsX),
		ClampCoord(py, minsY, maxsY),
		ClampCoord(pz, minsZ, maxsZ)
	};
}

inline float DistanceToAabb2D(
	const float minsX, const float minsY,
	const float maxsX, const float maxsY,
	const float px, const float py)
{
	const float cx = ClampCoord(px, minsX, maxsX);
	const float cy = ClampCoord(py, minsY, maxsY);
	const float dx = px - cx;
	const float dy = py - cy;
	return std::sqrt(dx * dx + dy * dy);
}

inline float DistanceToAabb3D(
	const float minsX, const float minsY, const float minsZ,
	const float maxsX, const float maxsY, const float maxsZ,
	const float px, const float py, const float pz)
{
	const Point3D c = ClosestPointOnAabb3D(minsX, minsY, minsZ, maxsX, maxsY, maxsZ, px, py, pz);
	const float dx = px - c.x;
	const float dy = py - c.y;
	const float dz = pz - c.z;
	return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline void LowerCopy(const char* src, char* dst, const std::size_t dstSize)
{
	if (dst == nullptr || dstSize == 0)
		return;
	dst[0] = '\0';
	if (src == nullptr)
		return;
	std::size_t n = 0;
	for (; src[n] != '\0' && n + 1 < dstSize; ++n)
		dst[n] = static_cast<char>(std::tolower(static_cast<unsigned char>(src[n])));
	dst[n] = '\0';
}

inline bool IsRoofOrCosmeticName(const char* targetName)
{
	char buf[96];
	LowerCopy(targetName, buf, sizeof(buf));
	return buf[0] != '\0' && std::strstr(buf, "roof") != nullptr;
}

inline bool IsOptionalRampOrWallName(const char* targetName)
{
	char buf[96];
	LowerCopy(targetName, buf, sizeof(buf));
	if (buf[0] == '\0')
		return false;
	if (std::strstr(buf, "wall") != nullptr)
		return true;
	if (std::strstr(buf, "gate") != nullptr)
		return true;
	if (std::strstr(buf, "ramp") != nullptr && std::strstr(buf, "dam") == nullptr)
		return true;
	return false;
}

inline bool IsObjectiveStructureName(const char* targetName)
{
	char buf[96];
	LowerCopy(targetName, buf, sizeof(buf));
	if (buf[0] == '\0')
		return false;
	if (std::strstr(buf, "roof") != nullptr || std::strstr(buf, "wall") != nullptr ||
		std::strstr(buf, "gate") != nullptr)
		return false;
	return std::strstr(buf, "bridge") != nullptr ||
		std::strstr(buf, "stair") != nullptr ||
		std::strstr(buf, "repairpad") != nullptr ||
		std::strstr(buf, "catwalk") != nullptr ||
		std::strstr(buf, "dam_ramp") != nullptr ||
		std::strstr(buf, "tower") != nullptr;
}

// Exact server binary buildability rules (CEngineerMapBrush::Spawn / InputDisable /
// CWeaponNFEngineerKit::PrimaryAttack 0x3cf625..0x3d0448):
// - enabled (health > 0, not EF_NODRAW, solid & not FSOLID_NOT_SOLID)
// - needs health (health < maxHealth, maxHealth > 0)
// - owned by neutral (team == 0, initialOwner=1) or same team (team == botTeam)
inline bool IsBrushBuildableByTeam(const MapBrushDescriptor& b, const int botTeam)
{
	if (!b.isMapBrush || (botTeam != 2 && botTeam != 3))
		return false;
	if (b.noDraw || b.notSolid || !b.solid)
		return false;
	if (b.health <= 0 || b.maxHealth <= 0 || b.health >= b.maxHealth)
		return false;
	return b.team == 0 || b.team == botTeam;
}

inline MapBrushRole ClassifyMapBrushRole(const MapBrushDescriptor& b, const int botTeam)
{
	if (!IsBrushBuildableByTeam(b, botTeam))
		return MapBrushRole::None;
	if (!b.fullyBuilt)
	{
		if (b.unbuiltBlocksNav)
			return MapBrushRole::RouteUnlock;
		if (IsRoofOrCosmeticName(b.targetName))
			return MapBrushRole::OptionalTactical;
		if (IsOptionalRampOrWallName(b.targetName) || b.nearBaseGate)
			return MapBrushRole::OptionalTactical;
		if (b.nearCapturePoint || IsObjectiveStructureName(b.targetName))
			return MapBrushRole::CaptureObjective;
		return MapBrushRole::OptionalTactical;
	}
	// Already built but damaged: only repair critical named objective bridges/ramps/stairs below 75% HP.
	if (!IsRoofOrCosmeticName(b.targetName) && !IsOptionalRampOrWallName(b.targetName) &&
		IsObjectiveStructureName(b.targetName) && b.health * 4 < b.maxHealth * 3)
		return MapBrushRole::DamagedRouteRepair;
	return MapBrushRole::OptionalTactical;
}

inline const char* RoleName(const MapBrushRole role)
{
	switch (role)
	{
	case MapBrushRole::RouteUnlock: return "route-unlock";
	case MapBrushRole::CaptureObjective: return "capture-objective";
	case MapBrushRole::DamagedRouteRepair: return "damaged-route-repair";
	case MapBrushRole::OptionalTactical: return "optional-tactical";
	default: return "none";
	}
}

inline int MaxBuildersForRole(const int maxHealth, const MapBrushRole role)
{
	switch (role)
	{
	case MapBrushRole::RouteUnlock:
		return maxHealth >= 200 ? 2 : 1;
	case MapBrushRole::CaptureObjective:
	case MapBrushRole::DamagedRouteRepair:
		return 1;
	default:
		return 0;
	}
}

inline float MaxRangeForRole(const MapBrushRole role)
{
	switch (role)
	{
	case MapBrushRole::RouteUnlock: return kRouteUnlockMaxDist;
	case MapBrushRole::CaptureObjective: return kCaptureObjectiveMaxDist;
	case MapBrushRole::DamagedRouteRepair: return kDamagedRouteRepairMaxDist;
	default: return 0.0f;
	}
}

inline SelectionResult SelectBestAutonomousMapBrush(
	const AutonomousSelectionContext& ctx,
	const MapBrushCandidate* cands,
	const std::size_t count)
{
	SelectionResult best;
	if (cands == nullptr || count == 0 || ctx.baseAlertActive ||
		(ctx.botTeam != 2 && ctx.botTeam != 3))
		return best;

	bool haveBest = false;
	for (std::size_t i = 0; i < count; ++i)
	{
		const MapBrushCandidate& c = cands[i];
		if (c.onCooldown || c.enemyVehicleBlocked || !c.navReachable)
			continue;
		const MapBrushRole role = ClassifyMapBrushRole(c.desc, ctx.botTeam);
		if (role == MapBrushRole::None || role == MapBrushRole::OptionalTactical)
			continue;
		const int maxBuilders = MaxBuildersForRole(c.desc.maxHealth, role);
		if (maxBuilders <= 0 || c.activeBuilders >= maxBuilders)
			continue;

		const float dist2D = DistanceToAabb2D(
			c.desc.minsX, c.desc.minsY, c.desc.maxsX, c.desc.maxsY, ctx.botX, ctx.botY);
		if (dist2D > MaxRangeForRole(role))
			continue;
		// On Commander maps during initial base opening, do not pull distant engineers off base
		// infrastructure; still allow opportunistic construction when already passing nearby.
		if (ctx.hasLivingCv && !ctx.baseOpeningReady && dist2D > kOpeningOpportunisticDist)
			continue;

		float score = dist2D;
		if (role == MapBrushRole::RouteUnlock)
			score -= 2000.0f;
		else if (role == MapBrushRole::CaptureObjective)
			score -= 600.0f;
		const float progressRatio = c.desc.maxHealth > 0 ?
			static_cast<float>(c.desc.health) / static_cast<float>(c.desc.maxHealth) : 0.0f;
		score -= 400.0f * progressRatio;
		score += 350.0f * static_cast<float>(c.activeBuilders);

		if (!haveBest || score < best.score ||
			(score == best.score && dist2D < best.dist2D))
		{
			haveBest = true;
			best.chosenIndex = static_cast<int>(i);
			best.role = role;
			best.dist2D = dist2D;
			best.score = score;
		}
	}
	return best;
}

// Bounded fixed-capacity per-bot cooldown table embedded inside EmpiresBuildAssignState
// (zero loose flags on CBotEmpires, zero heap allocations).
struct MapBrushCooldownTable
{
	static constexpr std::size_t kCapacity = 16;

	struct Slot
	{
		int entIndex = 0;
		float until = 0.0f;
	};

	Slot slots[kCapacity]{};

	void Clear()
	{
		for (std::size_t i = 0; i < kCapacity; ++i)
		{
			slots[i].entIndex = 0;
			slots[i].until = 0.0f;
		}
	}

	bool IsBlocked(const int entIndex, const float now) const
	{
		if (entIndex <= 0)
			return false;
		for (std::size_t i = 0; i < kCapacity; ++i)
		{
			if (slots[i].entIndex == entIndex && now < slots[i].until &&
				now + 600.0f >= slots[i].until) // guard against map-reset clock wrap
				return true;
		}
		return false;
	}

	void Record(const int entIndex, const float now, const float duration = kFailureCooldownSec)
	{
		if (entIndex <= 0 || duration <= 0.0f)
			return;
		std::size_t target = kCapacity;
		std::size_t oldest = 0;
		for (std::size_t i = 0; i < kCapacity; ++i)
		{
			if (slots[i].entIndex == entIndex)
			{
				slots[i].until = (std::max)(slots[i].until, now + duration);
				return;
			}
			if (target == kCapacity && (slots[i].entIndex == 0 || now >= slots[i].until))
				target = i;
			if (slots[i].until < slots[oldest].until)
				oldest = i;
		}
		const std::size_t idx = target < kCapacity ? target : oldest;
		slots[idx].entIndex = entIndex;
		slots[idx].until = now + duration;
	}
};

} // namespace EmpiresMapBrush

#endif // BOT_EMPIRES_MAP_BRUSH_H
