// Lean 2D threat map per team (influence map after CircuitAI): a coarse grid over the whole
// Source world (64 x 64 cells of 512 HU), rebuilt by the team director every 1.5 s only from
// fair team knowledge (EmpiresTeamIntel contacts, active hot zones, own building damage).
// Each source adds weight * (1 - distance / radius) to every cell centre in its radius, so the
// value falls off softly into neighbouring cells; Sample() interpolates bilinearly between centres.
//
// Two channels: CH_TOTAL (everything) and CH_VEHICLE (enemy tanks/APCs only, for the engineer
// blockade check). Vehicle-block marks remember a passage where an engineer stalled against a
// known enemy vehicle, so the next engineer is not sent blindly into the same spot.
//
// Cvar rcbot_empires_threat_map (default 0 during A/B). SDK-free, unit-tested offline
// (scripts/run_threat_map_tests.sh).
#ifndef BOT_EMPIRES_THREAT_MAP_H
#define BOT_EMPIRES_THREAT_MAP_H

#include <algorithm>
#include <cmath>
#include <cstring>

namespace EmpiresThreatMap
{
constexpr float kCellSize = 512.0f;
constexpr int kCells = 64;                 // 64 * 512 = 32768 = full Source world extent
constexpr float kWorldMin = -16384.0f;
constexpr int kCellCount = kCells * kCells;

enum Channel
{
	CH_TOTAL = 0,
	CH_VEHICLE = 1,
	kChannels = 2
};

// Source weights (threat at the source position) and falloff radii (HU).
constexpr float kInfantryWeight = 1.0f;
constexpr float kInfantryRadius = 1200.0f;  // rifle/SMG reach in practice
constexpr float kVehicleWeight = 3.0f;
constexpr float kVehicleRadius = 2000.0f;   // tank cannon + MG
constexpr float kApcWeight = 1.5f;
constexpr float kApcRadius = 1500.0f;
constexpr float kTurretWeight = 2.5f;       // Lv1 MG turret (21.4 DPS, 2000 HU); scaled up for Lv2 (3.5) / Lv3 (5.0)
constexpr float kTurretWeightLv2 = 3.5f;    // Lv2 MG turret (37.5 DPS, 3000 HU)
constexpr float kTurretWeightLv3 = 5.0f;    // Lv3 MG turret (75.0 DPS, 4000 HU)
constexpr float kHotZoneWeight = 2.0f;      // radius = hot-zone radius + one cell
constexpr float kOwnDamageWeight = 1.0f;    // own building under fire, attacker unseen
constexpr float kOwnDamageRadius = 800.0f;
constexpr float kMinAgeFactor = 0.5f;       // a contact at the end of its TTL keeps half its weight

// Engineer blockade (TODO 9.8): vehicle channel at or above this counts as "enemy vehicle here"
// (a tank within ~800 HU of the point).
constexpr float kVehicleBlockThreshold = 0.6f * kVehicleWeight;
constexpr int kMaxBlocks = 4;
constexpr float kBlockMinSeconds = 30.0f;   // a mark holds at least this long
constexpr float kBlockMaxSeconds = 120.0f;  // and at most this long, even if the vehicle stays
constexpr float kBlockRadius = 600.0f;      // a building within this of a mark counts as behind it

// Cover consumer (rcbot_empires_navmesh_hurt_cover / fight_cover).
constexpr float kCoverCostPerThreat = 300.0f;  // path units per threat unit at the cover spot
constexpr float kRetreatMinGain = 0.5f;        // threat drop needed for a retreat without LOS cover

inline float AgeFactor(float age, float ttl)
{
	if (ttl <= 0.0f)
		return 1.0f;
	const float t = (std::max)(0.0f, (std::min)(1.0f, age / ttl));
	return 1.0f - (1.0f - kMinAgeFactor) * t;
}

struct Block
{
	int building = -1;
	float pos[2] = { 0.0f, 0.0f };
	float since = -1.0e9f;
	bool used() const { return building > 0; }
};

struct Map
{
	float cell[kChannels][kCellCount];
	Block blocks[kMaxBlocks];
	int sources = 0;
	float peak = 0.0f;
	bool built = false;

	Map() { Reset(); }

	void Clear()
	{
		for (int c = 0; c < kChannels; ++c)
			for (int i = 0; i < kCellCount; ++i)
				cell[c][i] = 0.0f;
		sources = 0;
		peak = 0.0f;
	}

	void Reset()
	{
		Clear();
		for (Block& b : blocks)
			b = Block();
		built = false;
	}
};

inline float CellCentre(int index)
{
	return kWorldMin + (static_cast<float>(index) + 0.5f) * kCellSize;
}

inline int ClampCell(int index)
{
	return index < 0 ? 0 : (index >= kCells ? kCells - 1 : index);
}

// Adds one source. vehicle = also goes to CH_VEHICLE.
inline void Stamp(Map& map, float x, float y, float weight, float radius, bool vehicle)
{
	if (weight <= 0.0f || radius <= 0.0f || !std::isfinite(x) || !std::isfinite(y))
		return;
	const int x0 = ClampCell(static_cast<int>(std::floor((x - radius - kWorldMin) / kCellSize)));
	const int x1 = ClampCell(static_cast<int>(std::floor((x + radius - kWorldMin) / kCellSize)));
	const int y0 = ClampCell(static_cast<int>(std::floor((y - radius - kWorldMin) / kCellSize)));
	const int y1 = ClampCell(static_cast<int>(std::floor((y + radius - kWorldMin) / kCellSize)));
	for (int cy = y0; cy <= y1; ++cy)
	{
		const float dy = CellCentre(cy) - y;
		for (int cx = x0; cx <= x1; ++cx)
		{
			const float dx = CellCentre(cx) - x;
			const float d = std::sqrt(dx * dx + dy * dy);
			if (d >= radius)
				continue;
			const float v = weight * (1.0f - d / radius);
			const int i = cy * kCells + cx;
			map.cell[CH_TOTAL][i] += v;
			map.peak = (std::max)(map.peak, map.cell[CH_TOTAL][i]);
			if (vehicle)
				map.cell[CH_VEHICLE][i] += v;
		}
	}
	++map.sources;
}

enum SourceKind
{
	SRC_INFANTRY = 0,
	SRC_VEHICLE,     // tank / armed vehicle
	SRC_APC,
	SRC_TURRET,      // known enemy MG/rocket turret; radius = its range
	SRC_HOT_ZONE,    // own deaths cluster (team director hot zone); radius = zone radius
	SRC_OWN_DAMAGE   // own building or CV losing health, attacker unseen
};

// One fair input. age/ttl scale contacts down as they get older (ttl <= 0: no ageing).
// radius <= 0 takes the kind's default.
inline void AddSource(Map& map, SourceKind kind, float x, float y, float age, float ttl, float radius = 0.0f)
{
	const float f = AgeFactor(age, ttl);
	switch (kind)
	{
	case SRC_INFANTRY:
		Stamp(map, x, y, kInfantryWeight * f, radius > 0.0f ? radius : kInfantryRadius, false);
		break;
	case SRC_VEHICLE:
		Stamp(map, x, y, kVehicleWeight * f, radius > 0.0f ? radius : kVehicleRadius, true);
		break;
	case SRC_APC:
		Stamp(map, x, y, kApcWeight * f, radius > 0.0f ? radius : kApcRadius, true);
		break;
	case SRC_TURRET:
	{
		const float effRadius = radius > 0.0f ? radius : 2000.0f;
		const float w = effRadius >= 3500.0f ? kTurretWeightLv3 :
			(effRadius >= 2500.0f ? kTurretWeightLv2 : kTurretWeight);
		Stamp(map, x, y, w * f, effRadius, false);
		break;
	}
	case SRC_HOT_ZONE:
		Stamp(map, x, y, kHotZoneWeight * f, (radius > 0.0f ? radius : 500.0f) + kCellSize, false);
		break;
	case SRC_OWN_DAMAGE:
		Stamp(map, x, y, kOwnDamageWeight * f, radius > 0.0f ? radius : kOwnDamageRadius, false);
		break;
	}
}

// Bilinear between cell centres (soft across cell borders); 0 outside the world.
inline float Sample(const Map& map, float x, float y, Channel channel = CH_TOTAL)
{
	if (!std::isfinite(x) || !std::isfinite(y))
		return 0.0f;
	const float fx = (x - kWorldMin) / kCellSize - 0.5f;
	const float fy = (y - kWorldMin) / kCellSize - 0.5f;
	if (fx < -0.5f || fy < -0.5f || fx > kCells - 0.5f || fy > kCells - 0.5f)
		return 0.0f;
	const int ix = static_cast<int>(std::floor(fx));
	const int iy = static_cast<int>(std::floor(fy));
	const float tx = fx - static_cast<float>(ix);
	const float ty = fy - static_cast<float>(iy);
	const float* c = map.cell[channel];
	const auto at = [c](int cx, int cy) { return c[ClampCell(cy) * kCells + ClampCell(cx)]; };
	const float top = at(ix, iy) * (1.0f - tx) + at(ix + 1, iy) * tx;
	const float bottom = at(ix, iy + 1) * (1.0f - tx) + at(ix + 1, iy + 1) * tx;
	return top * (1.0f - ty) + bottom * ty;
}

inline int HotCells(const Map& map, float threshold)
{
	int n = 0;
	for (int i = 0; i < kCellCount; ++i)
		if (map.cell[CH_TOTAL][i] >= threshold)
			++n;
	return n;
}

// --- Engineer blockade marks (TODO 9.8) ---

inline bool BlockActive(const Map& map, const Block& b, float now)
{
	if (!b.used())
		return false;
	const float age = now - b.since;
	if (age < 0.0f || age >= kBlockMaxSeconds)
		return false;
	if (age < kBlockMinSeconds)
		return true;
	// After the minimum: only while the team still knows a vehicle there (half threshold: the
	// contact ages and its weight sinks before the TTL ends).
	return Sample(map, b.pos[0], b.pos[1], CH_VEHICLE) >= 0.5f * kVehicleBlockThreshold;
}

// Remembers that an engineer stalled at (x, y) against a known enemy vehicle on the way to
// `building`. Refreshes the building's mark (keeps its start), else takes a free or the oldest slot.
inline void MarkBlock(Map& map, int building, float x, float y, float now)
{
	if (building <= 0)
		return;
	Block* slot = nullptr;
	for (Block& b : map.blocks)
		if (b.building == building && BlockActive(map, b, now))
		{
			b.pos[0] = x;
			b.pos[1] = y;
			return;
		}
	for (Block& b : map.blocks)
		if (!BlockActive(map, b, now) && slot == nullptr)
			slot = &b;
	if (slot == nullptr)
	{
		slot = &map.blocks[0];
		for (Block& b : map.blocks)
			if (b.since < slot->since)
				slot = &b;
	}
	slot->building = building;
	slot->pos[0] = x;
	slot->pos[1] = y;
	slot->since = now;
}

// True while an engineer must not be sent to `building` (at bx, by): its own mark is active, or
// another active mark lies within kBlockRadius of it (same blocked passage, e.g. two buildings side
// by side behind one tank). outBlock gets the mark.
inline bool BuildingBlocked(const Map& map, int building, float bx, float by, float now, Block& outBlock)
{
	for (const Block& b : map.blocks)
	{
		if (!BlockActive(map, b, now))
			continue;
		const float dx = b.pos[0] - bx, dy = b.pos[1] - by;
		if (b.building == building || std::sqrt(dx * dx + dy * dy) <= kBlockRadius)
		{
			outBlock = b;
			return true;
		}
	}
	return false;
}

inline int ActiveBlocks(const Map& map, float now)
{
	int n = 0;
	for (const Block& b : map.blocks)
		if (BlockActive(map, b, now))
			++n;
	return n;
}

// --- Cover consumer ---

// Extra cost for a cover candidate in path units.
inline float CoverThreatCost(float threatAtSpot)
{
	return (std::max)(0.0f, threatAtSpot) * kCoverCostPerThreat;
}

// No line-of-sight cover: accept a reachable retreat spot only when it is clearly safer.
inline bool RetreatWorthIt(float threatHere, float threatSpot)
{
	return threatHere - threatSpot >= kRetreatMinGain;
}

// --- TODO 28c: Vehicle danger zones (destroyed friendly vehicles + known enemy turrets) ---
// Soft cost for BuildVehiclePath() (never blocks, so the only route stays passable).

constexpr int kMaxVehicleDangerSlots = 12;
constexpr float kVehicleLossDangerSeconds = 180.0f;
constexpr float kVehicleLossDangerRadius = 650.0f;
constexpr float kVehicleLossMergeRadius = 450.0f;
constexpr float kVehicleLossDangerWeight = 1.5f;
constexpr float kVehicleLossMaxWeight = 3.0f;
constexpr float kEnemyMlTurretDangerWeight = 1.2f;
constexpr float kEnemyMgTurretDangerWeight = 0.6f;

struct VehicleDangerSlot
{
	float pos[3] = { 0.0f, 0.0f, 0.0f };
	float radius = kVehicleLossDangerRadius;
	float weight = 0.0f;
	float createdAt = -1.0e9f;
	float expiresAt = -1.0e9f;
	int lastVehicleIndex = -1;

	bool active(float now) const { return weight > 0.0f && now >= createdAt && now < expiresAt; }
};

struct VehicleDangerMemory
{
	VehicleDangerSlot slots[kMaxVehicleDangerSlots];

	void Reset()
	{
		for (VehicleDangerSlot& s : slots)
			s = VehicleDangerSlot();
	}
};

// Decays a vehicle-loss slot smoothly from full weight at creation down to 25% near expiry.
inline float VehicleDangerDecayWeight(const VehicleDangerSlot& s, float now)
{
	if (!s.active(now))
		return 0.0f;
	const float dur = (std::max)(1.0f, s.expiresAt - s.createdAt);
	const float rem = (std::max)(0.0f, (std::min)(1.0f, (s.expiresAt - now) / dur));
	return s.weight * (0.25f + 0.75f * rem);
}

// Records a destroyed friendly combat vehicle at (x, y, z). Deduplicates repeated reports for
// the same vehicleIndex within 10 s, merges nearby losses within kVehicleLossMergeRadius, and
// stacks weight up to kVehicleLossMaxWeight. Returns true when memory changed.
inline bool RecordVehicleLoss(VehicleDangerMemory& mem, float x, float y, float z,
	int vehicleIndex, float now)
{
	for (VehicleDangerSlot& s : mem.slots)
	{
		if (!s.active(now))
			continue;
		if (vehicleIndex > 0 && s.lastVehicleIndex == vehicleIndex && now - s.createdAt < 10.0f)
			return false;
	}
	VehicleDangerSlot* merge = nullptr;
	float bestMergeDist = kVehicleLossMergeRadius;
	for (VehicleDangerSlot& s : mem.slots)
	{
		if (!s.active(now))
			continue;
		const float dx = s.pos[0] - x, dy = s.pos[1] - y;
		const float d = std::sqrt(dx * dx + dy * dy);
		if (d <= bestMergeDist)
		{
			bestMergeDist = d;
			merge = &s;
		}
	}
	if (merge != nullptr)
	{
		merge->pos[0] = 0.5f * (merge->pos[0] + x);
		merge->pos[1] = 0.5f * (merge->pos[1] + y);
		merge->pos[2] = 0.5f * (merge->pos[2] + z);
		merge->weight = (std::min)(kVehicleLossMaxWeight,
			VehicleDangerDecayWeight(*merge, now) + kVehicleLossDangerWeight);
		merge->createdAt = now;
		merge->expiresAt = now + kVehicleLossDangerSeconds;
		merge->lastVehicleIndex = vehicleIndex;
		return true;
	}
	VehicleDangerSlot* target = nullptr;
	for (VehicleDangerSlot& s : mem.slots)
		if (!s.active(now))
		{
			target = &s;
			break;
		}
	if (target == nullptr)
	{
		target = &mem.slots[0];
		for (VehicleDangerSlot& s : mem.slots)
			if (s.expiresAt < target->expiresAt)
				target = &s;
	}
	target->pos[0] = x;
	target->pos[1] = y;
	target->pos[2] = z;
	target->radius = kVehicleLossDangerRadius;
	target->weight = kVehicleLossDangerWeight;
	target->createdAt = now;
	target->expiresAt = now + kVehicleLossDangerSeconds;
	target->lastVehicleIndex = vehicleIndex;
	return true;
}

// =============================================================================
// TODO 74 (Wave 3A): Upgraded MG/ML turret classification, multi-slot threat
// tracking, earlier LOS-cover retreat & Grenadier counter-weapon selection.
// Verified against Empires 2.39 scripts_000.vpk:
//   MG Turret Lv1/2/3: range 2000 / 3000 / 4000 HU, ROF 0.14 / 0.08 / 0.04 s (21/38/75 DPS)
//   ML Turret Lv1/2/3: range 4500 / 4750 / 5000 HU, ROF 5 / 3 / 2 s (40 dmg)
// =============================================================================

constexpr int kMaxTeamTurretThreats = 4;
constexpr float kMgTurretRangeLv1 = 2000.0f;
constexpr float kMgTurretRangeLv2 = 3000.0f;
constexpr float kMgTurretRangeLv3 = 4000.0f;
constexpr float kMlTurretRangeLv1 = 4500.0f;
constexpr float kMlTurretRangeLv2 = 4750.0f;
constexpr float kMlTurretRangeLv3 = 5000.0f;
constexpr float kTurretCoverPreferMargin = 450.0f;      // deep inside killzone: duck into local LOS cover first
constexpr float kTurretRetreatOutsideClearance = 150.0f; // retreat finishes once safely past range + 150 HU
constexpr float kGrenadierTurretMaxDistLv1 = 4200.0f;
constexpr float kGrenadierTurretMaxDistLv23 = 6500.0f;

inline bool IsEmpiresMgTurretClass(const char* cls)
{
	return cls != nullptr &&
		std::strncmp(cls, "emp_building_", 13) == 0 &&
		std::strstr(cls, "mgturret") != nullptr &&
		std::strstr(cls, "physbox") == nullptr &&
		std::strstr(cls, "panel") == nullptr;
}

inline bool IsEmpiresMlTurretClass(const char* cls)
{
	return cls != nullptr &&
		std::strncmp(cls, "emp_building_", 13) == 0 &&
		std::strstr(cls, "mlturret") != nullptr &&
		std::strstr(cls, "physbox") == nullptr &&
		std::strstr(cls, "panel") == nullptr;
}

inline int TurretLevelFromModel(const char* model)
{
	if (model != nullptr)
	{
		if (std::strstr(model, "lvl3") != nullptr)
			return 3;
		if (std::strstr(model, "lvl2") != nullptr)
			return 2;
	}
	return 1;
}

inline float MgTurretRangeForLevel(int level)
{
	if (level >= 3)
		return kMgTurretRangeLv3;
	if (level == 2)
		return kMgTurretRangeLv2;
	return kMgTurretRangeLv1;
}

inline float MlTurretRangeForLevel(int level)
{
	if (level >= 3)
		return kMlTurretRangeLv3;
	if (level == 2)
		return kMlTurretRangeLv2;
	return kMlTurretRangeLv1;
}

inline float MgTurretThreatWeightForLevel(int level)
{
	if (level >= 3)
		return kTurretWeightLv3;
	if (level == 2)
		return kTurretWeightLv2;
	return kTurretWeight;
}

inline float MlTurretVehicleDangerWeightForLevel(int level)
{
	if (level >= 3)
		return 2.2f;
	if (level == 2)
		return 1.6f;
	return kEnemyMlTurretDangerWeight;
}

inline float MlTurretVehicleDangerRadiusForLevel(int level)
{
	if (level >= 3)
		return 2000.0f;
	if (level == 2)
		return 1700.0f;
	return 1400.0f;
}

struct TurretThreatEntry
{
	int entity = 0;
	float pos[3] = { 0.0f, 0.0f, 0.0f };
	float range = 0.0f;
	int level = 1;
	float until = 0.0f;
	bool confirmedHit = false;
};

// Inserts or updates a team-known enemy MG turret (up to kMaxTeamTurretThreats slots).
// Upgrades level/range in place when the same turret is upgraded; when full, evicts the
// lowest-level (and oldest) entry so Lv3/Lv2 turrets are never overwritten by Lv1 turrets.
inline int UpsertTurretThreat(TurretThreatEntry* slots, int cap, int entity,
	float x, float y, float z, float range, int level, float until, bool confirmedHit)
{
	if (slots == nullptr || cap <= 0 || entity <= 0)
		return -1;
	const int clampedLevel = level < 1 ? 1 : (level > 3 ? 3 : level);
	const float effRange = range > 0.0f ? range : MgTurretRangeForLevel(clampedLevel);
	for (int i = 0; i < cap; ++i)
	{
		if (slots[i].entity == entity)
		{
			slots[i].pos[0] = x;
			slots[i].pos[1] = y;
			slots[i].pos[2] = z;
			slots[i].level = (std::max)(slots[i].level, clampedLevel);
			slots[i].range = (std::max)(slots[i].range, effRange);
			slots[i].until = (std::max)(slots[i].until, until);
			slots[i].confirmedHit = slots[i].confirmedHit || confirmedHit;
			return i;
		}
	}
	int victim = -1;
	for (int i = 0; i < cap; ++i)
	{
		if (slots[i].entity <= 0)
		{
			victim = i;
			break;
		}
	}
	if (victim < 0)
	{
		victim = 0;
		for (int i = 1; i < cap; ++i)
		{
			if (slots[i].level < slots[victim].level ||
				(slots[i].level == slots[victim].level && slots[i].until < slots[victim].until))
			{
				victim = i;
			}
		}
		// Never evict a higher-level turret for a lower-level one.
		if (slots[victim].level > clampedLevel)
			return -1;
	}
	slots[victim].entity = entity;
	slots[victim].pos[0] = x;
	slots[victim].pos[1] = y;
	slots[victim].pos[2] = z;
	slots[victim].range = effRange;
	slots[victim].level = clampedLevel;
	slots[victim].until = until;
	slots[victim].confirmedHit = confirmedHit;
	return victim;
}

// Proactive cover trigger for team-known (fair-intel) enemy MG turrets before eating lethal fire.
// Lv2/Lv3 turrets (37.5-75 DPS at 3000-4000 HU) trigger immediate LOS cover upon entering sight
// inside their killzone (+100 HU early buffer for Lv3). Lv1 keeps reactive-on-hit handling unless
// deep inside (< 85% range) with clear sight.
inline bool ShouldTriggerProactiveTurretCover(int level, float range, float dist2d,
	bool hasLos, bool inVehicle, bool blockedByHigherOwner)
{
	if (!hasLos || inVehicle || blockedByHigherOwner || range <= 0.0f || dist2d < 0.0f)
		return false;
	if (level >= 3)
		return dist2d <= range + 20.0f;
	if (level == 2)
		return dist2d <= range;
	return false;
}

// True when the bot is deep enough inside a turret's killzone that running straight out of the
// full circle would cross open gunfire for too long — duck behind immediate local LOS cover first.
inline bool ShouldPreferLosCoverOverExit(float dist2d, float range, int level)
{
	if (range <= 0.0f)
		return false;
	const float toRim = range - dist2d;
	if (level >= 2)
		return toRim > kTurretCoverPreferMargin;
	return toRim > 750.0f;
}

// Returns non-null end reason when an active turret retreat should finish, nullptr to keep moving.
// Fixes the timeout bug where bots already safely outside range kept running toward a distant
// retreat point (or after respawn) until the 20 s deadline expired.
inline const char* TurretRetreatEndReason(float distToPoint, float distToTurret, float range,
	bool retreatIsLosCover, bool hasLosNow, bool scheduleEmpty, float now, float deadline)
{
	if (distToPoint < 120.0f)
		return "arrived";
	if (range > 0.0f && distToTurret >= range + kTurretRetreatOutsideClearance)
		return "outside";
	if (retreatIsLosCover && !hasLosNow && (scheduleEmpty || distToPoint < 220.0f))
		return "cover";
	if (scheduleEmpty && range > 0.0f && distToTurret >= range)
		return "outside";
	if (now > deadline)
		return "timeout";
	return nullptr;
}

enum class GrenadierTurretWeapon
{
	NONE = 0,
	MORTAR = 1,
	RPG = 2
};

// Selects Grenadier counter-weapon against a team-known enemy MG turret from outside its range.
// Bounds response distance (6500 HU for Lv2/3, 4200 HU for Lv1) so Grenadiers across the map
// do not hike 15000 HU. On Lv3 turrets (4000 HU), mortar flat reach (~4050 HU) leaves ~0 HU safe
// band, so guided RPG (2000 HU/s, beam-guided to 15000 HU) is chosen first whenever ammo exists.
inline GrenadierTurretWeapon DecideGrenadierTurretWeapon(int level, float range, float dist2d,
	bool hasMortar, bool hasRpg, float mortarMaxReach, int mortarFails, bool confirmedHitBySelf)
{
	const float maxRespondDist = level >= 2 ? kGrenadierTurretMaxDistLv23 : kGrenadierTurretMaxDistLv1;
	if (range <= 0.0f || dist2d > maxRespondDist)
		return GrenadierTurretWeapon::NONE;
	const bool mortarHasWindow = hasMortar && mortarFails < 2 && (mortarMaxReach >= range + 140.0f);
	if (level >= 3)
	{
		if (hasRpg)
			return GrenadierTurretWeapon::RPG;
		return mortarHasWindow ? GrenadierTurretWeapon::MORTAR : GrenadierTurretWeapon::NONE;
	}
	if (level == 2)
	{
		if (mortarHasWindow)
			return GrenadierTurretWeapon::MORTAR;
		return hasRpg ? GrenadierTurretWeapon::RPG : GrenadierTurretWeapon::NONE;
	}
	if (mortarHasWindow)
		return GrenadierTurretWeapon::MORTAR;
	if (hasRpg && (confirmedHitBySelf || mortarFails >= 2))
		return GrenadierTurretWeapon::RPG;
	return GrenadierTurretWeapon::NONE;
}
} // namespace EmpiresThreatMap

#endif
