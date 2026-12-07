#ifndef RCBOT_EMPIRES_PLACEMENT_FALLBACK_H
#define RCBOT_EMPIRES_PLACEMENT_FALLBACK_H

// Additive geometric building placement fallback for when EmpiresNativePlacement::CanPlaceNative()
// returns Result::Unavailable (Windows servers, patched Linux binaries, or diagnostic fallback mode).
//
// Engine-free core: all three-state arbitration, building collision specs (from Empires'
// scripts/buildings.txt), terrain/slope/water/hull evaluation, and server-rejection spot cooldowns
// live here so they are exhaustively verified by offline unit tests.

#include "bot_empires_native_placement.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

class Vector;

namespace EmpiresPlacementFallback
{
constexpr float kMaxBuildRange = 3950.0f;         // 50 HU margin inside CEmpGameRules::CanBuildAt (4000 HU)
constexpr float kCvCloseOverrideRange = 1000.0f;  // Empires skips enemy proximity within 1000 HU of own CV
constexpr float kEnemyTooCloseRange = 1050.0f;    // 50 HU margin over CheckForEnemiesTooClose (1000 HU)
constexpr float kMaxOriginGroundDelta = 64.0f;    // Max vertical mismatch between candidate and ground trace
constexpr float kMinHullBottomZ = 10.0f;          // Floor clearance for offsetZ == 0 types (turrets)
constexpr int kRingSampleCount = 8;               // Matches EmpBuildingPlacementRules::ForCircle(8, R)
constexpr float kRejectedSpotMaxDz = 128.0f;      // Keep multi-level maps independent across floors
constexpr std::size_t kMaxRejectedSpots = 32;     // Bounded per-commander rejection cache

enum class RejectReason
{
	None,
	NotMatchLive,
	InvalidOrigin,
	UnsupportedBuildingType,
	OutOfBuildRange,
	EnemyTooClose,
	NoGroundOrVoid,
	SkySurface,
	InWater,
	SlopeTooSteep,
	UnevenTerrain,
	HullObstructed,
	EntityOverlap,
	RejectedSpotCooldown,
	RuntimeUnavailable
};

inline const char* Name(RejectReason reason)
{
	switch (reason)
	{
	case RejectReason::None: return "none";
	case RejectReason::NotMatchLive: return "not-match-live";
	case RejectReason::InvalidOrigin: return "invalid-origin";
	case RejectReason::UnsupportedBuildingType: return "unsupported-building-type";
	case RejectReason::OutOfBuildRange: return "out-of-build-range";
	case RejectReason::EnemyTooClose: return "enemy-too-close";
	case RejectReason::NoGroundOrVoid: return "no-ground-or-void";
	case RejectReason::SkySurface: return "sky-surface";
	case RejectReason::InWater: return "in-water";
	case RejectReason::SlopeTooSteep: return "slope-too-steep";
	case RejectReason::UnevenTerrain: return "uneven-terrain";
	case RejectReason::HullObstructed: return "hull-obstructed";
	case RejectReason::EntityOverlap: return "entity-overlap";
	case RejectReason::RejectedSpotCooldown: return "rejected-spot-cooldown";
	case RejectReason::RuntimeUnavailable: return "runtime-unavailable";
	}
	return "unknown";
}

// Building placement volume from Empires scripts/buildings.txt (CollisionRadius, CollisionHeight,
// CollisionOffsetX/Y/Z) plus terrain flatness thresholds aligned with ForUnevenCylinderTraces (-50 HU).
struct BuildingCollisionSpec
{
	bool valid = false;
	float radius = 0.0f;
	float height = 0.0f;
	float offsetX = 0.0f;
	float offsetY = 0.0f;
	float offsetZ = 0.0f;
	float maxSlopeNormalZ = 0.90f;
	float maxRingDrop = 46.0f;
	float maxRingRise = 32.0f;
};

// buildingType follows CEmpBuildingParse::GetBuildingType (1 Barracks, 2 Radar, 3 Armory,
// 4 Repair, 5 VehicleFactory, 8 MGTurret, 9 MLTurret, 10 EngyCamera, 11 EngyRadar).
// team: 2 = NF, 3 = BE (Imp); unknown team uses the larger/conservative faction dimensions.
inline BuildingCollisionSpec SpecForBuilding(int buildingType, int team)
{
	const bool nf = (team == 2);
	const bool be = (team == 3);
	BuildingCollisionSpec spec;
	switch (buildingType)
	{
	case 0: // Refinery (placed via resource-point form, listed for completeness)
		spec.valid = true;
		spec.radius = 240.0f;
		spec.height = 220.0f;
		spec.offsetZ = 0.0f;
		spec.maxSlopeNormalZ = 0.90f;
		spec.maxRingDrop = 46.0f;
		spec.maxRingRise = 32.0f;
		return spec;
	case 1: // Barracks
		spec.valid = true;
		spec.radius = nf ? 350.0f : 375.0f;
		spec.height = be ? 185.0f : 210.0f;
		spec.offsetZ = 10.0f;
		spec.maxSlopeNormalZ = 0.92f;
		spec.maxRingDrop = 46.0f;
		spec.maxRingRise = 32.0f;
		return spec;
	case 2: // Radar
		spec.valid = true;
		spec.radius = nf ? 290.0f : 380.0f;
		spec.height = nf ? 390.0f : 420.0f;
		spec.offsetZ = 10.0f;
		spec.maxSlopeNormalZ = 0.92f;
		spec.maxRingDrop = 46.0f;
		spec.maxRingRise = 32.0f;
		return spec;
	case 3: // Armory
		spec.valid = true;
		spec.radius = nf ? 170.0f : 200.0f;
		spec.height = nf ? 190.0f : 200.0f;
		spec.offsetX = nf ? -10.0f : 0.0f;
		spec.offsetZ = 10.0f;
		spec.maxSlopeNormalZ = 0.90f;
		spec.maxRingDrop = 46.0f;
		spec.maxRingRise = 32.0f;
		return spec;
	case 4: // Repair Station
		spec.valid = true;
		spec.radius = nf ? 425.0f : 450.0f;
		spec.height = be ? 310.0f : 340.0f;
		spec.offsetX = be ? 25.0f : 0.0f;
		spec.offsetZ = 10.0f;
		spec.maxSlopeNormalZ = 0.93f;
		spec.maxRingDrop = 46.0f;
		spec.maxRingRise = 28.0f;
		return spec;
	case 5: // Vehicle Factory
		spec.valid = true;
		spec.radius = 600.0f;
		spec.height = be ? 300.0f : 500.0f;
		spec.offsetZ = 10.0f;
		spec.maxSlopeNormalZ = 0.94f;
		spec.maxRingDrop = 46.0f;
		spec.maxRingRise = 24.0f;
		return spec;
	case 8: // MGTurret
	case 9: // MLTurret
		spec.valid = true;
		spec.radius = 60.0f;
		spec.height = 60.0f;
		spec.offsetZ = 0.0f;
		spec.maxSlopeNormalZ = 0.86f;
		spec.maxRingDrop = 44.0f;
		spec.maxRingRise = 32.0f;
		return spec;
	case 10: // EngyCamera
	case 11: // EngyRadar
		spec.valid = true;
		spec.radius = 35.0f;
		spec.height = 45.0f;
		spec.offsetZ = 0.0f;
		spec.maxSlopeNormalZ = 0.86f;
		spec.maxRingDrop = 40.0f;
		spec.maxRingRise = 32.0f;
		return spec;
	default:
		return spec;
	}
}

inline float HullBottomOffsetZ(const BuildingCollisionSpec& spec)
{
	return spec.offsetZ > 0.0f ? spec.offsetZ : kMinHullBottomZ;
}

// Strict gate: only fall back to geometry when native placement is unavailable due to platform,
// binary/ABI mismatch, or explicit fallback testing (never bypass context/staleness/origin errors).
inline bool ShouldUseGeometricFallback(EmpiresNativePlacement::UnavailableReason reason)
{
	using R = EmpiresNativePlacement::UnavailableReason;
	switch (reason)
	{
	case R::None:
	case R::UnsupportedPlatform:
	case R::BinaryIdentityUnavailable:
	case R::CanBuildAtUnresolved:
	case R::GetAllObstructionsUnresolved:
	case R::FallbackForced:
		return true;
	default:
		return false;
	}
}

struct Resolution
{
	EmpiresNativePlacement::Result result = EmpiresNativePlacement::Result::Unavailable;
	bool usedFallback = false;
	RejectReason rejectReason = RejectReason::None;
};

// Strict three-state arbitration:
//   - Native Valid   -> Valid   (fallback NEVER invoked)
//   - Native Invalid -> Invalid (fallback NEVER invoked; never override a native rejection)
//   - Native Unavailable -> invokes geometric fallback ONLY when ShouldUseGeometricFallback(reason)
template <typename FallbackFn>
inline Resolution ResolveWithFallback(EmpiresNativePlacement::Result nativeResult,
	EmpiresNativePlacement::UnavailableReason nativeReason, FallbackFn&& fallbackCheck)
{
	Resolution out;
	if (nativeResult == EmpiresNativePlacement::Result::Valid)
	{
		out.result = EmpiresNativePlacement::Result::Valid;
		return out;
	}
	if (nativeResult == EmpiresNativePlacement::Result::Invalid)
	{
		out.result = EmpiresNativePlacement::Result::Invalid;
		return out;
	}
	if (!ShouldUseGeometricFallback(nativeReason))
	{
		out.result = EmpiresNativePlacement::Result::Unavailable;
		return out;
	}
	out.usedFallback = true;
	out.result = fallbackCheck(out.rejectReason);
	return out;
}

inline void RingSampleOffset(int index, float radius, float& outDx, float& outDy)
{
	constexpr float kTwoPiOver8 = 0.7853981633974483f;
	const float angle = static_cast<float>(index) * kTwoPiOver8;
	outDx = std::cos(angle) * radius;
	outDy = std::sin(angle) * radius;
}

struct Box3D
{
	float minX = 0.0f;
	float minY = 0.0f;
	float minZ = 0.0f;
	float maxX = 0.0f;
	float maxY = 0.0f;
	float maxZ = 0.0f;
};

inline bool BoxesOverlap3D(const Box3D& a, const Box3D& b)
{
	return a.minX < b.maxX && a.maxX > b.minX &&
		a.minY < b.maxY && a.maxY > b.minY &&
		a.minZ < b.maxZ && a.maxZ > b.minZ;
}

struct RingProbe
{
	bool hit = false;
	bool startSolid = false;
	bool hitSky = false;
	bool inWater = false;
	float groundZ = 0.0f;
	float normalZ = 0.0f;
};

struct GeometricProbeInput
{
	bool matchLive = true;
	bool originFinite = true;
	bool skipRange = false;

	bool hasOwnCv = false;
	float cvDistance = 1.0e9f;
	float nearestFriendlyDist = 1.0e9f;
	float nearestEnemyDist = 1.0e9f;

	float originZ = 0.0f;
	bool centerGroundHit = false;
	bool centerStartSolid = false;
	bool centerHitSky = false;
	bool centerInWater = false;
	float centerGroundZ = 0.0f;
	float centerNormalZ = 0.0f;

	bool hullClear = false;
	bool hullHitSkyOrNodraw = false;
	bool hullInWater = false;
	bool overlapsBlockingEntity = false;

	RingProbe ring[kRingSampleCount];
};

inline bool EvaluateRangeAndEnemies(bool skipRange, bool hasOwnCv, float cvDistance,
	float nearestFriendlyDist, float nearestEnemyDist, RejectReason* outReason = nullptr)
{
	const bool inCvRange = hasOwnCv && std::isfinite(cvDistance) && cvDistance <= kMaxBuildRange;
	const bool inFriendRange = std::isfinite(nearestFriendlyDist) && nearestFriendlyDist <= kMaxBuildRange;
	if (!skipRange && !inCvRange && !inFriendRange)
	{
		if (outReason != nullptr) *outReason = RejectReason::OutOfBuildRange;
		return false;
	}
	const bool closeToOwnCv = hasOwnCv && std::isfinite(cvDistance) && cvDistance <= kCvCloseOverrideRange;
	if (!closeToOwnCv && std::isfinite(nearestEnemyDist) && nearestEnemyDist < kEnemyTooCloseRange)
	{
		if (outReason != nullptr) *outReason = RejectReason::EnemyTooClose;
		return false;
	}
	return true;
}

inline EmpiresNativePlacement::Result EvaluateGeometry(const BuildingCollisionSpec& spec,
	const GeometricProbeInput& in, RejectReason* outReason = nullptr)
{
	auto reject = [&](RejectReason reason)
	{
		if (outReason != nullptr) *outReason = reason;
		return EmpiresNativePlacement::Result::Invalid;
	};

	if (outReason != nullptr) *outReason = RejectReason::None;
	if (!in.matchLive)
		return reject(RejectReason::NotMatchLive);
	if (!in.originFinite || !std::isfinite(in.originZ))
		return reject(RejectReason::InvalidOrigin);
	if (!spec.valid || spec.radius <= 0.0f || spec.height <= 0.0f)
		return reject(RejectReason::UnsupportedBuildingType);

	RejectReason rangeReason = RejectReason::None;
	if (!EvaluateRangeAndEnemies(in.skipRange, in.hasOwnCv, in.cvDistance,
		in.nearestFriendlyDist, in.nearestEnemyDist, &rangeReason))
		return reject(rangeReason);

	if (in.centerStartSolid || !in.centerGroundHit || !std::isfinite(in.centerGroundZ) ||
		!std::isfinite(in.centerNormalZ))
		return reject(RejectReason::NoGroundOrVoid);
	if (in.centerHitSky)
		return reject(RejectReason::SkySurface);
	if (in.centerInWater)
		return reject(RejectReason::InWater);
	if (std::fabs(in.centerGroundZ - in.originZ) > kMaxOriginGroundDelta)
		return reject(RejectReason::NoGroundOrVoid);
	if (in.centerNormalZ < spec.maxSlopeNormalZ)
		return reject(RejectReason::SlopeTooSteep);

	for (int i = 0; i < kRingSampleCount; ++i)
	{
		const RingProbe& rp = in.ring[i];
		if (rp.hitSky)
			return reject(RejectReason::SkySurface);
		if (rp.inWater)
			return reject(RejectReason::InWater);
		if (rp.startSolid || !rp.hit || !std::isfinite(rp.groundZ) || !std::isfinite(rp.normalZ))
			return reject(RejectReason::UnevenTerrain);
		if (rp.normalZ < spec.maxSlopeNormalZ)
			return reject(RejectReason::SlopeTooSteep);
		const float drop = in.centerGroundZ - rp.groundZ;
		const float rise = rp.groundZ - in.centerGroundZ;
		if (drop > spec.maxRingDrop || rise > spec.maxRingRise)
			return reject(RejectReason::UnevenTerrain);
	}

	if (in.hullInWater)
		return reject(RejectReason::InWater);
	if (in.hullHitSkyOrNodraw)
		return reject(RejectReason::SkySurface);
	if (!in.hullClear)
		return reject(RejectReason::HullObstructed);
	if (in.overlapsBlockingEntity)
		return reject(RejectReason::EntityOverlap);

	return EmpiresNativePlacement::Result::Valid;
}

inline float SpotRejectionRadius(int buildingType, int team = 0)
{
	const BuildingCollisionSpec spec = SpecForBuilding(buildingType, team);
	if (!spec.valid)
		return 240.0f;
	const float scaled = spec.radius * 0.65f;
	if (scaled < 160.0f) return 160.0f;
	if (scaled > 350.0f) return 350.0f;
	return scaled;
}

// Escalating per-spot suppression TTL after server-rejected emp_build attempts:
// 60 s -> 120 s -> 240 s, capped at 300 s. Prevents repeated attempts at an invisible no-build zone.
inline float SpotRejectionTtlSeconds(int rejections)
{
	float ttl = 60.0f;
	for (int i = 1; i < rejections && ttl < 300.0f; ++i)
		ttl *= 2.0f;
	return ttl > 300.0f ? 300.0f : ttl;
}

struct RejectedSpotEntry
{
	int buildingType = -1;
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float radius = 240.0f;
	float recordedAt = 0.0f;
	float until = 0.0f;
	int rejections = 1;
};

class RejectedSpotCache
{
public:
	void Clear() { m_entries.clear(); }
	bool Empty() const { return m_entries.empty(); }
	std::size_t Size() const { return m_entries.size(); }

	void Prune(float now)
	{
		m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(),
			[now](const RejectedSpotEntry& e) {
				// Expire past TTL, or clear if clock jumped backwards (map change / reset).
				return now >= e.until || now + 1.0f < e.recordedAt;
			}),
			m_entries.end());
	}

	void Record(int buildingType, int team, float x, float y, float z, float now)
	{
		if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(now))
			return;
		Prune(now);
		const float radius = SpotRejectionRadius(buildingType, team);
		for (RejectedSpotEntry& e : m_entries)
		{
			if (e.buildingType != buildingType)
				continue;
			const float dx = e.x - x;
			const float dy = e.y - y;
			const float dz = std::fabs(e.z - z);
			if (dx * dx + dy * dy <= e.radius * e.radius && dz <= kRejectedSpotMaxDz)
			{
				++e.rejections;
				e.x = x;
				e.y = y;
				e.z = z;
				e.radius = (std::max)(e.radius, radius);
				e.recordedAt = now;
				e.until = now + SpotRejectionTtlSeconds(e.rejections);
				return;
			}
		}
		if (m_entries.size() >= kMaxRejectedSpots)
		{
			auto oldest = std::min_element(m_entries.begin(), m_entries.end(),
				[](const RejectedSpotEntry& a, const RejectedSpotEntry& b) { return a.until < b.until; });
			if (oldest != m_entries.end())
				m_entries.erase(oldest);
		}
		RejectedSpotEntry entry;
		entry.buildingType = buildingType;
		entry.x = x;
		entry.y = y;
		entry.z = z;
		entry.radius = radius;
		entry.recordedAt = now;
		entry.rejections = 1;
		entry.until = now + SpotRejectionTtlSeconds(1);
		m_entries.push_back(entry);
	}

	bool IsBlocked(int buildingType, float x, float y, float z, float now) const
	{
		for (const RejectedSpotEntry& e : m_entries)
		{
			if (e.buildingType != buildingType)
				continue;
			if (now >= e.until || now + 1.0f < e.recordedAt)
				continue;
			if (std::fabs(e.z - z) > kRejectedSpotMaxDz)
				continue;
			const float dx = e.x - x;
			const float dy = e.y - y;
			if (dx * dx + dy * dy < e.radius * e.radius)
				return true;
		}
		return false;
	}

private:
	std::vector<RejectedSpotEntry> m_entries;
};

// Engine-backed entry point (implemented in bot_empires_placement_fallback.cpp):
// Calls EmpiresNativePlacement::CanPlaceNative() first and executes the geometric fallback
// exclusively when CanPlaceNative() returns Result::Unavailable with a platform/ABI reason.
Resolution CanPlaceWithFallback(const EmpiresNativePlacement::ContextIdentity& context,
	const Vector& origin, int buildingType, EmpiresNativePlacement::Diagnostics* diagnostics = nullptr,
	bool skipRange = false);
}

#endif
