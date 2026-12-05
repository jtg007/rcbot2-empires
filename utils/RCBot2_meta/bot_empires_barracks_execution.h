#ifndef RCBOT_EMPIRES_BARRACKS_EXECUTION_H
#define RCBOT_EMPIRES_BARRACKS_EXECUTION_H
#include "bot_empires_spatial.h"
#include <cstdio>
namespace EmpiresBarracksExecution
{
enum class Status { SpatialFailure, CommandContextFailure, NativeBuildRejected, Requested, AlreadyAttempted };
inline const char* Name(Status s)
{
	switch (s) {
	case Status::SpatialFailure: return "SPATIAL_FAILURE";
	case Status::CommandContextFailure: return "COMMAND_CONTEXT_FAILURE";
	case Status::NativeBuildRejected: return "NATIVE_BUILD_REJECTED";
	case Status::Requested: return "REQUESTED";
	default: return "ALREADY_ATTEMPTED";
	}
}
struct Attempt { bool consumed = false; unsigned requests = 0; Status status = Status::SpatialFailure; };
// Six-argument dispatcher form: emp_build type x y z yaw. Pitch/roll default
// to zero; zero yaw is accepted by the parser, not validated by Spatial v1.
// Submission is not success: callers must observe the resulting native entity.
template<class Revalidate, class Sender>
Status Execute(Attempt& attempt, const EmpiresSpatial::SearchResult& search,
	bool commanderContext, Revalidate revalidate, Sender send)
{
	if (attempt.consumed) return Status::AlreadyAttempted;
	attempt.consumed = true;
	if (search.status != EmpiresSpatial::Status::Found || !search.hasSelected ||
		search.selected.nativeValidity != EmpiresNativePlacement::Result::Valid || !EmpiresSpatial::Finite(search.selected.origin))
		return attempt.status = Status::SpatialFailure;
	if (!commanderContext) return attempt.status = Status::CommandContextFailure;
	const auto& origin = search.selected.origin;
	const auto validity = revalidate(origin);
	if (validity == EmpiresNativePlacement::Result::Unavailable) return attempt.status = Status::CommandContextFailure;
	if (validity != EmpiresNativePlacement::Result::Valid) return attempt.status = Status::NativeBuildRejected;
	char command[160];
	const int size = snprintf(command, sizeof(command), "emp_build 1 %.9g %.9g %.9g 0\n", double(origin.x), double(origin.y), double(origin.z));
	if (size <= 0 || static_cast<unsigned>(size) >= sizeof(command)) return attempt.status = Status::CommandContextFailure;
	if (!send(command)) return attempt.status = Status::CommandContextFailure;
	++attempt.requests;
	return attempt.status = Status::Requested;
}
// Forward only the single synchronously observed creation, never a nearest
// building guess. The bridge receives the native entity incarnation.
template<class Assign>
const char* AssignCreatedBarracks(Status status, int newCount, int index, int serial, int team, Assign assign)
{
 if (status != Status::Requested || newCount != 1 || index <= 0 || serial < 0)
  return "BUILDING_REFERENCE_FAILURE";
 return assign(index, serial, team);
}
Status ExecuteNative(Attempt& attempt, const EmpiresNativePlacement::ContextIdentity& context,
	const EmpiresSpatial::SearchResult& search, EmpiresNativePlacement::Diagnostics& diagnostics);

// Dead-bot spawn validation & fallback selection (Wave 1):
// A cached spawn building becomes invalid as soon as it is destroyed, unbuilt, disabled, or enemy-owned.
inline bool IsCachedSpawnStillValid(bool entityExists, bool enabled,
	bool friendly, bool fullyBuilt, bool destroyed)
{
	return entityExists && enabled && friendly && fullyBuilt && !destroyed;
}

struct SpawnFallbackCandidate
{
	int spawnId = -1;
	bool enabled = false;
	bool valid = false;
	bool ownLaneBarracks = false;
	bool activeBarracks = false;
	bool spawnApc = false;
	bool cvFallback = false;
	float frontDistance = 1.0e9f;
};

// Priority order when reselecting a dead bot's spawn after losing its cached barracks:
//   1. Own lane active barracks
//   2. Any other active friendly barracks
//   3. Friendly spawn APC
//   4. Command Vehicle / base fallback (or any remaining enabled valid spawn)
inline int SelectDeadFallbackSpawn(const SpawnFallbackCandidate* candidates, int count,
	int excludeSpawnId = -1, const char** outTier = nullptr)
{
	if (candidates == nullptr || count <= 0)
		return -1;
	bool hasNonExcluded = false;
	for (int i = 0; i < count; ++i)
	{
		if (candidates[i].valid && candidates[i].enabled &&
			(excludeSpawnId < 0 || candidates[i].spawnId != excludeSpawnId))
		{
			hasNonExcluded = true;
			break;
		}
	}
	auto tierOf = [](const SpawnFallbackCandidate& c) -> int
	{
		if (c.ownLaneBarracks) return 0;
		if (c.activeBarracks) return 1;
		if (c.spawnApc) return 2;
		if (c.cvFallback) return 3;
		return 4;
	};
	static const char* const kTierNames[5] = {
		"own-lane-barracks", "other-barracks", "spawn-apc", "cv-base", "fallback"
	};
	const SpawnFallbackCandidate* best = nullptr;
	int bestTier = 99;
	for (int i = 0; i < count; ++i)
	{
		const SpawnFallbackCandidate& c = candidates[i];
		if (!c.valid || !c.enabled || c.spawnId < 0)
			continue;
		if (hasNonExcluded && excludeSpawnId >= 0 && c.spawnId == excludeSpawnId)
			continue;
		const int tier = tierOf(c);
		if (best == nullptr || tier < bestTier ||
			(tier == bestTier && c.frontDistance < best->frontDistance))
		{
			best = &c;
			bestTier = tier;
		}
	}
	if (best == nullptr)
		return -1;
	if (outTier != nullptr)
		*outTier = kTierNames[bestTier];
	return best->spawnId;
}

// User feedback 04.12. (2nd forward barracks unused): base-alert spawn pull only applies to
// designated defenders (ROLE_DEFENSE) or unassigned engineers when the alert threatens the CV or
// core base (<= 3500 HU from CV / not a distant field refinery).
inline bool ShouldBaseAlertPullSpawn(bool isDefenseRole, bool isEngineer, bool hasAssignedLane,
	bool alertIsCoreBase)
{
	if (isDefenseRole)
		return true;
	return isEngineer && !hasAssignedLane && alertIsCoreBase;
}

struct ForwardSpawnOption
{
	int spawnId = -1;
	float frontDist2D = 1.0e9f;
	float cvDist2D = 0.0f;
	bool isCapPoint = false;
	bool enabled = false;
};

// User feedback 04.12.: when multiple forward barracks exist (>= 2500 HU from own CV) within a
// 2000-HU front band of the foremost one, distribute bots without a lane-specific spawn across
// them by squad/client hash instead of stacking 100% on a single forward barracks.
// Returns the chosen spawnId, or -1 if fewer than 2 eligible forward barracks exist.
inline int SelectDistributedForwardSpawn(const ForwardSpawnOption* opts, int count, int selectorKey)
{
	if (opts == nullptr || count < 2)
		return -1;
	float bestFront = 1.0e9f;
	for (int i = 0; i < count; ++i)
	{
		if (!opts[i].enabled || opts[i].isCapPoint || opts[i].spawnId < 0 || opts[i].cvDist2D < 2500.0f)
			continue;
		if (opts[i].frontDist2D < bestFront)
			bestFront = opts[i].frontDist2D;
	}
	if (bestFront >= 1.0e8f)
		return -1;
	int eligible[16];
	int n = 0;
	for (int i = 0; i < count && n < 16; ++i)
	{
		if (!opts[i].enabled || opts[i].isCapPoint || opts[i].spawnId < 0 || opts[i].cvDist2D < 2500.0f)
			continue;
		if (opts[i].frontDist2D <= bestFront + 2000.0f)
			eligible[n++] = opts[i].spawnId;
	}
	if (n < 2)
		return -1;
	// Deterministic ascending sort by spawnId so distribution does not depend on entity iteration order.
	for (int a = 1; a < n; ++a)
	{
		const int key = eligible[a];
		int b = a - 1;
		while (b >= 0 && eligible[b] > key)
		{
			eligible[b + 1] = eligible[b];
			--b;
		}
		eligible[b + 1] = key;
	}
	const int idx = (selectorKey >= 0 ? selectorKey : -selectorKey) % n;
	return eligible[idx];
}
}
#endif
