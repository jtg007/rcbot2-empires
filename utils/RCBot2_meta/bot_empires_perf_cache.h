#ifndef __RCBOT_EMPIRES_PERF_CACHE_H__
#define __RCBOT_EMPIRES_PERF_CACHE_H__

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <unordered_set>
#include <vector>

namespace EmpiresPerf
{
// ---------------------------------------------------------------------------
// 1. Central Tick World Snapshot classification & staleness logic
// ---------------------------------------------------------------------------
enum class SnapshotCategory : std::uint8_t
{
	None = 0,
	Building,
	EngineerWall,
	MapWall,
	Sensor,
	ResourcePoint,
	CapPoint,
	Vehicle,
	CommanderVehicle,
	Crate,
	VehiclePhysbox,
	PropDynamic,
	VehicleClip
};

inline SnapshotCategory ClassifyEntityClass(const char* cls)
{
	if (cls == nullptr || cls[0] == '\0')
		return SnapshotCategory::None;
	if (std::strcmp(cls, "emp_vehicle") == 0)
		return SnapshotCategory::Vehicle;
	if (std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0)
		return SnapshotCategory::CommanderVehicle;
	if (std::strcmp(cls, "emp_resource_point") == 0)
		return SnapshotCategory::ResourcePoint;
	if (std::strcmp(cls, "emp_cap_point") == 0)
		return SnapshotCategory::CapPoint;
	if (std::strcmp(cls, "emp_eng_crate") == 0)
		return SnapshotCategory::Crate;
	if (std::strcmp(cls, "emp_eng_camera") == 0 || std::strcmp(cls, "emp_eng_radar") == 0)
		return SnapshotCategory::Sensor;
	if (std::strncmp(cls, "emp_eng_wall", 12) == 0)
		return SnapshotCategory::EngineerWall;
	if (std::strcmp(cls, "emp_eng_map_model") == 0 || std::strcmp(cls, "emp_eng_map_brush") == 0)
		return SnapshotCategory::MapWall;
	if (std::strcmp(cls, "prop_dynamic") == 0)
		return SnapshotCategory::PropDynamic;
	if (std::strcmp(cls, "func_vehicleclip") == 0)
		return SnapshotCategory::VehicleClip;
	if (std::strncmp(cls, "emp_building_", 13) == 0)
	{
		if (std::strstr(cls, "physbox") != nullptr)
			return SnapshotCategory::VehiclePhysbox;
		if (std::strstr(cls, "panel") != nullptr)
			return SnapshotCategory::None;
		return SnapshotCategory::Building;
	}
	return SnapshotCategory::None;
}

struct TickSnapshotTracker
{
	int lastTick = -1;
	int lastSlowTick = -1;
	static constexpr int kSlowRefreshTicks = 33; // ~0.5 s at 66 tick

	bool NeedsRefresh(const int currentTick) const
	{
		return lastTick != currentTick || currentTick < lastTick;
	}

	bool NeedsSlowRefresh(const int currentTick) const
	{
		return lastSlowTick < 0 || currentTick < lastSlowTick ||
			(currentTick - lastSlowTick) >= kSlowRefreshTicks;
	}

	void MarkRefreshed(const int currentTick, const bool slowRefreshed)
	{
		lastTick = currentTick;
		if (slowRefreshed)
			lastSlowTick = currentTick;
	}

	void Reset()
	{
		lastTick = -1;
		lastSlowTick = -1;
	}
};

// ---------------------------------------------------------------------------
// 2. Incremental Nav-Area obstacle cache for walls, wrecks, and buildings
//    Keyed by (entIndex, serial, quantizedMins/Maxs, solidFlags, halfWidth)
//    with fast entity-ID exemption filter and dead-entity pruning.
// ---------------------------------------------------------------------------
struct ObstacleCacheKey
{
	int entIndex = 0;
	int serial = 0;
	int mins[3] = {0, 0, 0};
	int maxs[3] = {0, 0, 0};
	int solidFlags = 0;
	int tightHalf = 16;

	static int QuantizeCoord(const float v)
	{
		return static_cast<int>(std::floor(v));
	}

	static ObstacleCacheKey Make(const int index, const int entSerial,
		const float mnX, const float mnY, const float mnZ,
		const float mxX, const float mxY, const float mxZ,
		const int flags, const float half)
	{
		ObstacleCacheKey k;
		k.entIndex = index;
		k.serial = entSerial;
		k.mins[0] = QuantizeCoord(mnX);
		k.mins[1] = QuantizeCoord(mnY);
		k.mins[2] = QuantizeCoord(mnZ);
		k.maxs[0] = QuantizeCoord(mxX);
		k.maxs[1] = QuantizeCoord(mxY);
		k.maxs[2] = QuantizeCoord(mxZ);
		k.solidFlags = flags;
		k.tightHalf = static_cast<int>(half);
		return k;
	}

	bool operator<(const ObstacleCacheKey& o) const
	{
		if (entIndex != o.entIndex) return entIndex < o.entIndex;
		if (serial != o.serial) return serial < o.serial;
		if (solidFlags != o.solidFlags) return solidFlags < o.solidFlags;
		if (tightHalf != o.tightHalf) return tightHalf < o.tightHalf;
		for (int i = 0; i < 3; ++i)
			if (mins[i] != o.mins[i]) return mins[i] < o.mins[i];
		for (int i = 0; i < 3; ++i)
			if (maxs[i] != o.maxs[i]) return maxs[i] < o.maxs[i];
		return false;
	}

	bool operator==(const ObstacleCacheKey& o) const
	{
		return entIndex == o.entIndex && serial == o.serial &&
			solidFlags == o.solidFlags && tightHalf == o.tightHalf &&
			mins[0] == o.mins[0] && mins[1] == o.mins[1] && mins[2] == o.mins[2] &&
			maxs[0] == o.maxs[0] && maxs[1] == o.maxs[1] && maxs[2] == o.maxs[2];
	}
};

struct CachedAreaHit
{
	unsigned areaId = 0;
	float cx = 0.0f;
	float cy = 0.0f;
	float cz = 0.0f;
};

struct ObstacleAreaEntry
{
	std::vector<CachedAreaHit> narrow;
	std::vector<CachedAreaHit> wide;
	std::vector<unsigned> nearIds;
	std::uint64_t lastSeenEpoch = 0;
};

class IncrementalObstacleCache
{
public:
	template <typename ComputeFn>
	const ObstacleAreaEntry& GetOrCompute(const ObstacleCacheKey& key, ComputeFn&& compute, bool* outCacheHit = nullptr)
	{
		auto it = m_entries.find(key);
		if (it != m_entries.end())
		{
			it->second.lastSeenEpoch = m_epoch;
			if (outCacheHit != nullptr)
				*outCacheHit = true;
			++m_hits;
			return it->second;
		}
		if (outCacheHit != nullptr)
			*outCacheHit = false;
		++m_misses;
		ObstacleAreaEntry entry = compute();
		entry.lastSeenEpoch = m_epoch;
		auto res = m_entries.emplace(key, std::move(entry));
		return res.first->second;
	}

	void BeginEpoch()
	{
		++m_epoch;
	}

	// Prune entries not touched for more than maxStaleEpochs (avoids full cache wipes on moving CVs/rebuilt walls).
	std::size_t PruneStale(const std::uint64_t maxStaleEpochs = 32)
	{
		if (m_entries.size() <= 512)
			return 0;
		std::size_t removed = 0;
		for (auto it = m_entries.begin(); it != m_entries.end(); )
		{
			if (m_epoch > it->second.lastSeenEpoch + maxStaleEpochs)
			{
				it = m_entries.erase(it);
				++removed;
			}
			else
			{
				++it;
			}
		}
		return removed;
	}

	void Clear()
	{
		m_entries.clear();
		m_epoch = 0;
		m_hits = 0;
		m_misses = 0;
	}

	std::size_t Size() const { return m_entries.size(); }
	std::uint64_t Hits() const { return m_hits; }
	std::uint64_t Misses() const { return m_misses; }

	// Fast O(1) entity-ID exemption check for an engineer's actively built wall.
	static bool IsExemptEntity(const int entIndex, const int exemptEntIndex)
	{
		return exemptEntIndex > 0 && entIndex == exemptEntIndex;
	}

private:
	std::map<ObstacleCacheKey, ObstacleAreaEntry> m_entries;
	std::uint64_t m_epoch = 0;
	std::uint64_t m_hits = 0;
	std::uint64_t m_misses = 0;
};

// ---------------------------------------------------------------------------
// 3. Global Per-Tick Heavy Frame Budget (Token Bucket)
// ---------------------------------------------------------------------------
class FrameHeavyBudget
{
public:
	static constexpr float kUrgentShortDistance = 600.0f;

	void BeginTick(const int tickCount, const long long budgetUs)
	{
		if (tickCount != m_tick)
		{
			m_tick = tickCount;
			m_spentUs = 0;
			m_opsThisTick = 0;
		}
		m_budgetUs = budgetUs;
	}

	// Short local combat/evasion paths (dist <= 600 HU) or urgent ops always run immediately.
	// The first heavy op of any tick is always allowed so a single heavy call can never starve.
	bool CanStart(const bool urgent = false, const float straightDist = 1.0e9f)
	{
		if (m_budgetUs <= 0 || urgent || straightDist <= kUrgentShortDistance)
			return true;
		if (m_opsThisTick == 0)
			return true;
		if (m_spentUs < m_budgetUs)
			return true;
		++m_deferredCount;
		return false;
	}

	void Consume(const long long us)
	{
		if (us > 0)
			m_spentUs += us;
		++m_opsThisTick;
	}

	long long SpentUs() const { return m_spentUs; }
	int OpsThisTick() const { return m_opsThisTick; }
	std::uint64_t DeferredCount() const { return m_deferredCount; }

	void Reset()
	{
		m_tick = -1;
		m_spentUs = 0;
		m_opsThisTick = 0;
		m_deferredCount = 0;
	}

private:
	int m_tick = -1;
	long long m_budgetUs = 2500;
	long long m_spentUs = 0;
	int m_opsThisTick = 0;
	std::uint64_t m_deferredCount = 0;
};

// ---------------------------------------------------------------------------
// 4. Vehicle Repair Aim & 1100-HU Lookahead Cache Validators
// ---------------------------------------------------------------------------
inline float AngleDeltaDeg(const float a, const float b)
{
	float d = std::fmod(a - b, 360.0f);
	if (d > 180.0f) d -= 360.0f;
	if (d < -180.0f) d += 360.0f;
	return std::fabs(d);
}

inline float Dist3DSq(const float ax, const float ay, const float az,
	const float bx, const float by, const float bz)
{
	const float dx = ax - bx;
	const float dy = ay - by;
	const float dz = az - bz;
	return dx * dx + dy * dy + dz * dz;
}

struct RepairAimCacheEntry
{
	static constexpr float kMaxAgeSec = 0.45f;
	static constexpr float kMaxMoveHU = 12.0f;
	static constexpr float kMaxYawDeg = 5.0f;

	bool valid = false;
	int vehicleIndex = -1;
	int vehicleSerial = -1;
	float cachedAt = -10.0f;
	float botEye[3] = {0.0f, 0.0f, 0.0f};
	float vehOrigin[3] = {0.0f, 0.0f, 0.0f};
	float vehYaw = 0.0f;
	float preferredFace[3] = {0.0f, 0.0f, 0.0f};
	bool hit = false;
	float outAim[3] = {0.0f, 0.0f, 0.0f};
	float outHitDist = 999.0f;

	bool Matches(const int vIdx, const int vSerial, const float now,
		const float eyeX, const float eyeY, const float eyeZ,
		const float vOx, const float vOy, const float vOz, const float vYaw,
		const float faceX, const float faceY, const float faceZ) const
	{
		if (!valid || vehicleIndex != vIdx || vehicleSerial != vSerial)
			return false;
		if (now < cachedAt || (now - cachedAt) > kMaxAgeSec)
			return false;
		constexpr float kMoveSq = kMaxMoveHU * kMaxMoveHU;
		if (Dist3DSq(botEye[0], botEye[1], botEye[2], eyeX, eyeY, eyeZ) > kMoveSq)
			return false;
		if (Dist3DSq(vehOrigin[0], vehOrigin[1], vehOrigin[2], vOx, vOy, vOz) > kMoveSq)
			return false;
		if (AngleDeltaDeg(vehYaw, vYaw) > kMaxYawDeg)
			return false;
		if (Dist3DSq(preferredFace[0], preferredFace[1], preferredFace[2], faceX, faceY, faceZ) > kMoveSq)
			return false;
		return true;
	}
};

struct VehicleLookaheadCacheEntry
{
	static constexpr float kMaxAgeSec = 0.20f;
	static constexpr float kMaxMoveHU = 45.0f;
	static constexpr float kMaxHeadingDeg = 8.0f;

	bool valid = false;
	float cachedAt = -10.0f;
	float origin[3] = {0.0f, 0.0f, 0.0f};
	float heading = 0.0f;
	std::size_t routeIndex = 0;
	std::size_t routeSize = 0;
	std::size_t pickedIndex = 0;
	bool narrow = false;
	std::size_t gateRouteIndex = static_cast<std::size_t>(-1);

	bool Matches(const float now, const float ox, const float oy, const float oz,
		const float curHeading, const std::size_t rIdx, const std::size_t rSize) const
	{
		if (!valid || routeIndex != rIdx || routeSize != rSize)
			return false;
		if (now < cachedAt || (now - cachedAt) > kMaxAgeSec)
			return false;
		constexpr float kMoveSq = kMaxMoveHU * kMaxMoveHU;
		if (Dist3DSq(origin[0], origin[1], origin[2], ox, oy, oz) > kMoveSq)
			return false;
		if (AngleDeltaDeg(heading, curHeading) > kMaxHeadingDeg)
			return false;
		return true;
	}
};

} // namespace EmpiresPerf

#endif // __RCBOT_EMPIRES_PERF_CACHE_H__
