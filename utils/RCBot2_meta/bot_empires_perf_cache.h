#ifndef __RCBOT_EMPIRES_PERF_CACHE_H__
#define __RCBOT_EMPIRES_PERF_CACHE_H__

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace EmpiresPerf
{
// ---------------------------------------------------------------------------
// 0. SendProp / DataMap cache key (supports borrowed lookup + owned storage)
// ---------------------------------------------------------------------------
struct PropKey
{
	const void* tableOwner = nullptr; // const ServerClass* or const datamap_t*
	const char* propName = nullptr;
	std::string ownedName;

	const char* ResolvedName() const
	{
		return propName != nullptr ? propName : ownedName.c_str();
	}

	bool operator==(const PropKey& o) const
	{
		if (tableOwner != o.tableOwner)
			return false;
		if (propName != nullptr && propName == o.propName)
			return true;
		return std::strcmp(ResolvedName(), o.ResolvedName()) == 0;
	}
};

struct PropKeyHash
{
	std::size_t operator()(const PropKey& k) const
	{
		std::size_t h = reinterpret_cast<std::uintptr_t>(k.tableOwner) * 2654435761u;
		const char* s = k.ResolvedName();
		while (*s != '\0')
		{
			h = (h * 131u) ^ static_cast<unsigned char>(*s);
			++s;
		}
		return h;
	}
};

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
	VehicleClip,
	MovableGate
};

inline bool IsLockGateBrushName(const char* targetName)
{
	if (targetName == nullptr || targetName[0] == '\0')
		return false;
	char buf[128] = {};
	std::size_t n = 0;
	for (; targetName[n] != '\0' && n + 1 < sizeof(buf); ++n)
		buf[n] = static_cast<char>(std::tolower(static_cast<unsigned char>(targetName[n])));
	buf[n] = '\0';
	return std::strstr(buf, "lock") != nullptr || std::strstr(buf, "gate") != nullptr ||
		std::strstr(buf, "door") != nullptr || std::strstr(buf, "block") != nullptr;
}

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
	if (std::strcmp(cls, "func_vehicleclip") == 0 || std::strcmp(cls, "func_clip_vphysics") == 0)
		return SnapshotCategory::VehicleClip;
	if (std::strcmp(cls, "func_movelinear") == 0 || std::strcmp(cls, "func_door") == 0 ||
		std::strcmp(cls, "func_door_rotating") == 0 || std::strcmp(cls, "func_brush") == 0)
		return SnapshotCategory::MovableGate;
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
	std::size_t PruneStale(const std::uint64_t maxStaleEpochs = 64)
	{
		if (m_entries.size() <= 1024)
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
// 2b. Etappe B3: Composite AreasUnderBuildings Epoch Cache (SDK-free)
//     Caches the deduplicated union of (narrowIds, wideOnlyHits, rawGapIds)
//     across the entire solid-obstacle set per (exact obstacle keys, tightHalf,
//     forVehicle) epoch. Avoids N-box std::map lookups, per-call hash-set
//     allocations, and O(B^2) gap union-find on every BuildVehiclePath() call
//     while remaining 100% equivalent to AreasUnderBuildingsLegacy().
// ---------------------------------------------------------------------------
struct OccupiedEpochBoxInput
{
	ObstacleCacheKey key;
	float minsX = 0.0f;
	float minsY = 0.0f;
	float maxsX = 0.0f;
	float maxsY = 0.0f;
};

struct OccupiedEpochEntry
{
	std::uint64_t signatureHash = 0;
	int tightHalf = 16;
	bool forVehicle = false;
	bool hasGapData = false;
	std::vector<ObstacleCacheKey> boxKeys;   // exact collision-free key list
	std::vector<unsigned> narrowIds;         // always blocked (except startId/goalId)
	std::vector<CachedAreaHit> wideOnlyHits; // blocked unless nearEnd / startId / goalId
	std::vector<unsigned> rawGapIds;         // areas in nearIds of >= 2 connected box groups, minus narrowIds
	std::uint64_t lastUsedSeq = 0;
};

inline std::uint64_t MixFnv1a64(std::uint64_t h, const std::uint64_t v)
{
	h ^= v;
	return h * 1099511628211ULL;
}

inline std::uint64_t ComputeOccupiedEpochSignature(
	const std::vector<OccupiedEpochBoxInput>& boxes, const int tightHalf, const bool forVehicle)
{
	std::uint64_t h = 14695981039346656037ULL;
	h = MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(tightHalf)));
	h = MixFnv1a64(h, forVehicle ? 1ULL : 0ULL);
	h = MixFnv1a64(h, static_cast<std::uint64_t>(boxes.size()));
	for (const OccupiedEpochBoxInput& b : boxes)
	{
		h = MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.key.entIndex)));
		h = MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.key.serial)));
		h = MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.key.solidFlags)));
		for (int i = 0; i < 3; ++i)
			h = MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.key.mins[i])));
		for (int i = 0; i < 3; ++i)
			h = MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.key.maxs[i])));
	}
	return h;
}

class OccupiedEpochCache
{
public:
	static constexpr std::size_t kMaxSlots = 12;

	template <typename BoxLookupFn>
	const OccupiedEpochEntry& GetOrBuild(
		const std::vector<OccupiedEpochBoxInput>& boxes,
		const int tightHalf,
		const bool forVehicle,
		const bool needGapData,
		BoxLookupFn&& lookupBox,
		bool* outCacheHit = nullptr)
	{
		const std::uint64_t sig = ComputeOccupiedEpochSignature(boxes, tightHalf, forVehicle);
		int partialMatchIndex = -1;
		for (std::size_t s = 0; s < m_slots.size(); ++s)
		{
			OccupiedEpochEntry& slot = m_slots[s];
			if (slot.signatureHash != sig || slot.tightHalf != tightHalf ||
				slot.forVehicle != forVehicle || slot.boxKeys.size() != boxes.size())
				continue;
			bool exact = true;
			for (std::size_t i = 0; i < boxes.size(); ++i)
			{
				if (!(slot.boxKeys[i] == boxes[i].key))
				{
					exact = false;
					break;
				}
			}
			if (!exact)
				continue;
			if (!needGapData || slot.hasGapData)
			{
				slot.lastUsedSeq = ++m_useSeq;
				++m_hits;
				if (outCacheHit != nullptr)
					*outCacheHit = true;
				return slot;
			}
			partialMatchIndex = static_cast<int>(s);
			break;
		}

		++m_misses;
		if (outCacheHit != nullptr)
			*outCacheHit = false;

		OccupiedEpochEntry* target = nullptr;
		if (partialMatchIndex >= 0)
		{
			target = &m_slots[static_cast<std::size_t>(partialMatchIndex)];
		}
		else if (m_slots.size() < kMaxSlots)
		{
			m_slots.emplace_back();
			target = &m_slots.back();
		}
		else
		{
			std::size_t lru = 0;
			for (std::size_t s = 1; s < m_slots.size(); ++s)
				if (m_slots[s].lastUsedSeq < m_slots[lru].lastUsedSeq)
					lru = s;
			target = &m_slots[lru];
		}

		const std::size_t n = boxes.size();
		std::vector<const ObstacleAreaEntry*> boxEntries(n, nullptr);
		for (std::size_t i = 0; i < n; ++i)
			boxEntries[i] = &lookupBox(i);

		if (partialMatchIndex < 0)
		{
			target->signatureHash = sig;
			target->tightHalf = tightHalf;
			target->forVehicle = forVehicle;
			target->hasGapData = false;
			target->boxKeys.resize(n);
			for (std::size_t i = 0; i < n; ++i)
				target->boxKeys[i] = boxes[i].key;
			target->narrowIds.clear();
			target->wideOnlyHits.clear();
			target->rawGapIds.clear();

			std::unordered_set<unsigned> narrowSet;
			for (std::size_t i = 0; i < n; ++i)
			{
				for (const CachedAreaHit& h : boxEntries[i]->narrow)
				{
					if (narrowSet.insert(h.areaId).second)
						target->narrowIds.push_back(h.areaId);
				}
			}
			std::unordered_set<unsigned> wideSet;
			for (std::size_t i = 0; i < n; ++i)
			{
				for (const CachedAreaHit& h : boxEntries[i]->wide)
				{
					if (narrowSet.count(h.areaId) != 0)
						continue;
					if (wideSet.insert(h.areaId).second)
						target->wideOnlyHits.push_back(h);
				}
			}
		}

		if (needGapData && !target->hasGapData)
		{
			target->rawGapIds.clear();
			if (n >= 2)
			{
				std::unordered_set<unsigned> narrowSet(target->narrowIds.begin(), target->narrowIds.end());
				std::vector<int> group(n);
				for (std::size_t a = 0; a < n; ++a)
					group[a] = static_cast<int>(a);
				auto findRoot = [&](int x) {
					int r = x;
					while (group[static_cast<std::size_t>(r)] != r)
						r = group[static_cast<std::size_t>(r)];
					while (group[static_cast<std::size_t>(x)] != r)
					{
						const int next = group[static_cast<std::size_t>(x)];
						group[static_cast<std::size_t>(x)] = r;
						x = next;
					}
					return r;
				};
				for (std::size_t a = 0; a < n; ++a)
				{
					for (std::size_t b = a + 1; b < n; ++b)
					{
						if (boxes[a].minsX <= boxes[b].maxsX + 16.0f && boxes[b].minsX <= boxes[a].maxsX + 16.0f &&
							boxes[a].minsY <= boxes[b].maxsY + 16.0f && boxes[b].minsY <= boxes[a].maxsY + 16.0f)
						{
							group[static_cast<std::size_t>(findRoot(static_cast<int>(a)))] = findRoot(static_cast<int>(b));
						}
					}
				}
				std::unordered_map<unsigned, int> firstGroup;
				std::unordered_set<unsigned> emittedGap;
				for (std::size_t a = 0; a < n; ++a)
				{
					const int g = findRoot(static_cast<int>(a));
					for (const unsigned id : boxEntries[a]->nearIds)
					{
						if (narrowSet.count(id) != 0)
							continue;
						auto it = firstGroup.find(id);
						if (it == firstGroup.end())
							firstGroup.emplace(id, g);
						else if (it->second != g && emittedGap.insert(id).second)
							target->rawGapIds.push_back(id);
					}
				}
			}
			target->hasGapData = true;
		}

		target->lastUsedSeq = ++m_useSeq;
		return *target;
	}

	void Clear()
	{
		m_slots.clear();
		m_useSeq = 0;
		m_hits = 0;
		m_misses = 0;
	}

	std::size_t Size() const { return m_slots.size(); }
	std::uint64_t Hits() const { return m_hits; }
	std::uint64_t Misses() const { return m_misses; }

private:
	std::vector<OccupiedEpochEntry> m_slots;
	std::uint64_t m_useSeq = 0;
	std::uint64_t m_hits = 0;
	std::uint64_t m_misses = 0;
};

template <typename EmitOccupiedFn, typename IsOccupiedFn, typename EmitGapFn>
inline std::size_t StampOccupiedEpochEntry(
	const OccupiedEpochEntry& entry,
	const unsigned startId,
	const unsigned goalId,
	const float fromX,
	const float fromY,
	const float toX,
	const float toY,
	const bool startBoxedIn,
	const float keepOutNearEnds,
	const bool wantGaps,
	EmitOccupiedFn&& emitOccupied,
	IsOccupiedFn&& isOccupied,
	EmitGapFn&& emitGap)
{
	const float keepOutSq = keepOutNearEnds * keepOutNearEnds;
	std::size_t count = 0;
	for (const unsigned id : entry.narrowIds)
	{
		if (id == startId || id == goalId)
			continue;
		emitOccupied(id);
		++count;
	}
	for (const CachedAreaHit& hit : entry.wideOnlyHits)
	{
		if (hit.areaId == startId || hit.areaId == goalId)
			continue;
		bool nearEnd = false;
		if (startBoxedIn)
		{
			const float dx = hit.cx - fromX;
			const float dy = hit.cy - fromY;
			if (dx * dx + dy * dy < keepOutSq)
				nearEnd = true;
		}
		if (!nearEnd)
		{
			const float dx = hit.cx - toX;
			const float dy = hit.cy - toY;
			if (dx * dx + dy * dy < keepOutSq)
				nearEnd = true;
		}
		if (!nearEnd)
		{
			emitOccupied(hit.areaId);
			++count;
		}
	}
	if (wantGaps && entry.hasGapData)
	{
		for (const unsigned id : entry.rawGapIds)
		{
			if (id == startId || id == goalId || isOccupied(id))
				continue;
			emitGap(id);
		}
	}
	return count;
}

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

// ---------------------------------------------------------------------------
// 5. P0-b: Multi-slot Vehicle Repair-Pad Cooldown Table (allocation-free)
//    Replaces the single-slot skipPadStation + fallbackSkippedPad override
//    that caused 348x pad-entry-no-path A* loops (#67 on emp_streetsoffire).
// ---------------------------------------------------------------------------
class VehiclePadCooldownTable
{
public:
	static constexpr std::size_t kMaxSlots = 6;
	static constexpr float kDefaultSkipSeconds = 60.0f;
	static constexpr float kInvalidateMoveDist = 900.0f;
	static constexpr float kMaxReasonableWindowSec = 300.0f;

	struct Slot
	{
		int stationEntIndex = -1;
		float untilTime = 0.0f;
		float recordedX = 0.0f;
		float recordedY = 0.0f;
		std::uint64_t recordedEpoch = 0;
	};

	void Clear()
	{
		for (std::size_t i = 0; i < kMaxSlots; ++i)
			m_slots[i] = Slot{};
	}

	bool IsSlotActive(const Slot& s, const float now, const float posX, const float posY,
		const std::uint64_t worldEpoch) const
	{
		if (s.stationEntIndex <= 0)
			return false;
		if (now >= s.untilTime || (s.untilTime - now) > kMaxReasonableWindowSec)
			return false;
		if (worldEpoch != 0 && s.recordedEpoch != 0 && worldEpoch != s.recordedEpoch)
			return false;
		const float dx = posX - s.recordedX;
		const float dy = posY - s.recordedY;
		if (dx * dx + dy * dy > kInvalidateMoveDist * kInvalidateMoveDist)
			return false;
		return true;
	}

	bool IsSkipped(const int stationEntIndex, const float now, const float posX, const float posY,
		const std::uint64_t worldEpoch) const
	{
		if (stationEntIndex <= 0)
			return false;
		for (std::size_t i = 0; i < kMaxSlots; ++i)
		{
			if (m_slots[i].stationEntIndex == stationEntIndex &&
				IsSlotActive(m_slots[i], now, posX, posY, worldEpoch))
			{
				return true;
			}
		}
		return false;
	}

	void MarkSkipped(const int stationEntIndex, const float now, const float durationSec,
		const float posX, const float posY, const std::uint64_t worldEpoch)
	{
		if (stationEntIndex <= 0 || durationSec <= 0.0f)
			return;
		const float until = now + (std::min)(durationSec, kMaxReasonableWindowSec);
		int target = -1;
		for (std::size_t i = 0; i < kMaxSlots; ++i)
		{
			if (m_slots[i].stationEntIndex == stationEntIndex)
			{
				target = static_cast<int>(i);
				break;
			}
		}
		if (target < 0)
		{
			for (std::size_t i = 0; i < kMaxSlots; ++i)
			{
				if (!IsSlotActive(m_slots[i], now, posX, posY, worldEpoch))
				{
					target = static_cast<int>(i);
					break;
				}
			}
		}
		if (target < 0)
		{
			target = 0;
			for (std::size_t i = 1; i < kMaxSlots; ++i)
				if (m_slots[i].untilTime < m_slots[static_cast<std::size_t>(target)].untilTime)
					target = static_cast<int>(i);
		}
		Slot& dst = m_slots[static_cast<std::size_t>(target)];
		dst.stationEntIndex = stationEntIndex;
		dst.untilTime = until;
		dst.recordedX = posX;
		dst.recordedY = posY;
		dst.recordedEpoch = worldEpoch;
	}

	std::size_t ActiveCount(const float now, const float posX, const float posY,
		const std::uint64_t worldEpoch) const
	{
		std::size_t n = 0;
		for (std::size_t i = 0; i < kMaxSlots; ++i)
			if (IsSlotActive(m_slots[i], now, posX, posY, worldEpoch))
				++n;
		return n;
	}

private:
	Slot m_slots[kMaxSlots] = {};
};

// ---------------------------------------------------------------------------
// 6. P0-b: BuildVehiclePath Pass-Escalation Short-Circuit & Epoch-Coupled
//    Unreachable Cache (allocation-free, 100% faithful to obstacle/gate epochs)
// ---------------------------------------------------------------------------
struct VehiclePassEscalationInput
{
	bool passSucceeded = false;
	bool staticTopologicallyUnreachable = false;
	bool hasBlockedStartExits = false;
	bool anyBlockedStartExitUnvisited = false;
	bool sawStrictNarrowBlock = false;
	bool anyStrictNarrowTargetUnvisited = false;
};

struct VehiclePassEscalationResult
{
	bool runDropStartBlocksPass = false;
	bool runRelaxedNarrowPass = false;
	bool shortCircuitedTopological = false;
};

inline VehiclePassEscalationResult EvaluateVehiclePassEscalation(const VehiclePassEscalationInput& in)
{
	VehiclePassEscalationResult res;
	if (in.passSucceeded)
		return res;
	if (in.staticTopologicallyUnreachable)
	{
		res.shortCircuitedTopological = true;
		return res;
	}
	res.runDropStartBlocksPass = in.hasBlockedStartExits && in.anyBlockedStartExitUnvisited;
	res.runRelaxedNarrowPass = in.sawStrictNarrowBlock && in.anyStrictNarrowTargetUnvisited;
	res.shortCircuitedTopological = !res.runDropStartBlocksPass && !res.runRelaxedNarrowPass;
	return res;
}

inline std::int16_t QuantizeVehicleWidthBucket(const float width)
{
	const float clamped = (std::max)(80.0f, width);
	return static_cast<std::int16_t>(std::lround(clamped / 20.0f));
}

inline std::int16_t QuantizeVehicleWaterBucket(const float maxWaterDepth)
{
	if (maxWaterDepth <= 0.0f)
		return 0;
	return static_cast<std::int16_t>(std::lround(maxWaterDepth / 8.0f));
}

inline std::int16_t QuantizeVehicleClimbBucket(const float maxClimbDeg)
{
	if (maxClimbDeg <= 0.0f)
		return 0;
	return static_cast<std::int16_t>(std::lround(maxClimbDeg / 5.0f));
}

struct VehicleUnreachableKey
{
	std::uint32_t startArea = 0;
	std::uint32_t goalArea = 0;
	std::int16_t widthBucket = 0;
	std::int16_t heightBucket = 0;
	std::int16_t waterDepthBucket = 0;
	std::int16_t maxClimbBucket = 0;
	std::uint8_t flags = 0; // bit 0: allowPartial, bit 1: startBoxedIn, bit 2: forVehicle
	std::uint64_t occupiedEpoch = 0;
	std::uint64_t clipsEpoch = 0;
	std::uint32_t blockGen = 0;

	static std::uint8_t PackFlags(const bool allowPartial, const bool startBoxedIn, const bool forVehicle)
	{
		return static_cast<std::uint8_t>(
			(allowPartial ? 1u : 0u) |
			(startBoxedIn ? 2u : 0u) |
			(forVehicle ? 4u : 0u));
	}
};

class VehicleUnreachableCache
{
public:
	static constexpr std::size_t kMaxSlots = 128;
	static constexpr float kPartialPosTolerance = 160.0f;

	struct Entry
	{
		bool valid = false;
		VehicleUnreachableKey key;
		int failedResult = 0;
		float expiresAt = 0.0f;
		float ttlSec = 0.0f;
		std::uint64_t lastUsedSeq = 0;
		float fromX = 0.0f;
		float fromY = 0.0f;
		float toX = 0.0f;
		float toY = 0.0f;
	};

	void Clear()
	{
		for (std::size_t i = 0; i < kMaxSlots; ++i)
			m_slots[i] = Entry{};
		m_useSeq = 0;
		m_hits = 0;
		m_misses = 0;
	}

	static bool IsEntryAlive(const Entry& e, const float now)
	{
		return e.valid && now < e.expiresAt && now >= (e.expiresAt - e.ttlSec - 0.01f);
	}

	bool Lookup(const VehicleUnreachableKey& query, const float now,
		const float fromX, const float fromY, const float toX, const float toY,
		int* outFailedResult = nullptr)
	{
		const bool queryPartial = (query.flags & 1u) != 0u;
		const std::uint8_t baseFlags = static_cast<std::uint8_t>(query.flags & ~1u);
		constexpr float kTolSq = kPartialPosTolerance * kPartialPosTolerance;
		for (std::size_t i = 0; i < kMaxSlots; ++i)
		{
			Entry& e = m_slots[i];
			if (!IsEntryAlive(e, now))
				continue;
			if (e.key.startArea != query.startArea || e.key.goalArea != query.goalArea)
				continue;
			if (e.key.occupiedEpoch != query.occupiedEpoch ||
				e.key.clipsEpoch != query.clipsEpoch ||
				e.key.blockGen != query.blockGen)
				continue;
			if (e.key.widthBucket != query.widthBucket ||
				e.key.heightBucket != query.heightBucket ||
				e.key.waterDepthBucket != query.waterDepthBucket ||
				e.key.maxClimbBucket != query.maxClimbBucket)
				continue;
			if ((e.key.flags & ~1u) != baseFlags)
				continue;
			const bool entryPartial = (e.key.flags & 1u) != 0u;
			if (queryPartial && !entryPartial)
				continue;
			if (queryPartial)
			{
				const float dfx = fromX - e.fromX;
				const float dfy = fromY - e.fromY;
				const float dtx = toX - e.toX;
				const float dty = toY - e.toY;
				if (dfx * dfx + dfy * dfy > kTolSq || dtx * dtx + dty * dty > kTolSq)
					continue;
			}
			e.lastUsedSeq = ++m_useSeq;
			++m_hits;
			if (outFailedResult != nullptr)
				*outFailedResult = e.failedResult;
			return true;
		}
		++m_misses;
		return false;
	}

	void Remember(const VehicleUnreachableKey& key, const int failedResult, const float now,
		const float ttlSec, const float fromX, const float fromY, const float toX, const float toY)
	{
		if (ttlSec <= 0.0f)
			return;
		int target = -1;
		for (std::size_t i = 0; i < kMaxSlots; ++i)
		{
			const Entry& e = m_slots[i];
			if (IsEntryAlive(e, now) &&
				e.key.startArea == key.startArea && e.key.goalArea == key.goalArea &&
				e.key.widthBucket == key.widthBucket && e.key.heightBucket == key.heightBucket &&
				e.key.waterDepthBucket == key.waterDepthBucket &&
				e.key.maxClimbBucket == key.maxClimbBucket && e.key.flags == key.flags &&
				e.key.occupiedEpoch == key.occupiedEpoch && e.key.clipsEpoch == key.clipsEpoch &&
				e.key.blockGen == key.blockGen)
			{
				target = static_cast<int>(i);
				break;
			}
		}
		if (target < 0)
		{
			for (std::size_t i = 0; i < kMaxSlots; ++i)
			{
				if (!IsEntryAlive(m_slots[i], now))
				{
					target = static_cast<int>(i);
					break;
				}
			}
		}
		if (target < 0)
		{
			target = 0;
			for (std::size_t i = 1; i < kMaxSlots; ++i)
				if (m_slots[i].lastUsedSeq < m_slots[static_cast<std::size_t>(target)].lastUsedSeq)
					target = static_cast<int>(i);
		}
		Entry& dst = m_slots[static_cast<std::size_t>(target)];
		dst.valid = true;
		dst.key = key;
		dst.failedResult = failedResult;
		dst.ttlSec = ttlSec;
		dst.expiresAt = now + ttlSec;
		dst.lastUsedSeq = ++m_useSeq;
		dst.fromX = fromX;
		dst.fromY = fromY;
		dst.toX = toX;
		dst.toY = toY;
	}

	std::size_t ActiveCount(const float now) const
	{
		std::size_t n = 0;
		for (std::size_t i = 0; i < kMaxSlots; ++i)
			if (IsEntryAlive(m_slots[i], now))
				++n;
		return n;
	}

	std::uint64_t Hits() const { return m_hits; }
	std::uint64_t Misses() const { return m_misses; }

private:
	Entry m_slots[kMaxSlots] = {};
	std::uint64_t m_useSeq = 0;
	std::uint64_t m_hits = 0;
	std::uint64_t m_misses = 0;
};

// ---------------------------------------------------------------------------
// 7. P0-b: Global Vehicle Replan Throttling During Local Turn / Stall Recovery
//    Prevents stationary/pivoting vehicles from hammering global 3-pass A*
//    while executing local turn maneuvers or waiting on an unchanged failed goal.
// ---------------------------------------------------------------------------
struct VehicleReplanThrottleInput
{
	bool hasRoute = false;
	bool routeFailed = false;
	bool goalShifted = false;
	bool wallOrQuarantineInvalidated = false;
	bool inLocalTurnOrRecovery = false;
	float speed = 0.0f;
	float movedSinceLastReplan = 0.0f;
	float elapsedSinceLastReplan = 0.0f;
	bool epochChangedSinceLastReplan = false;
};

inline bool ShouldDeferVehiclePeriodicReplan(const VehicleReplanThrottleInput& in)
{
	if (in.goalShifted || in.wallOrQuarantineInvalidated || in.epochChangedSinceLastReplan)
		return false;
	if (!in.hasRoute && !in.routeFailed)
		return false;
	if (in.inLocalTurnOrRecovery && in.hasRoute &&
		in.movedSinceLastReplan < 200.0f && in.elapsedSinceLastReplan < 10.0f)
		return true;
	if (in.routeFailed && in.speed < 60.0f &&
		in.movedSinceLastReplan < 150.0f && in.elapsedSinceLastReplan < 10.0f)
		return true;
	return false;
}

} // namespace EmpiresPerf

#endif // __RCBOT_EMPIRES_PERF_CACHE_H__
