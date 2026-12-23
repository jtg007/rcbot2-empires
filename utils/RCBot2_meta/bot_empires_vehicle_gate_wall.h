// Pure-C++ SDK-free contract for vehicle navigation around thin dynamic barriers
// (player-capacity auto doors, func_clip_vphysics, placed emp_eng_walls, built map walls)
// and epoch-coupled unreachable strategic goal suppression.
#ifndef __BOT_EMPIRES_VEHICLE_GATE_WALL_H__
#define __BOT_EMPIRES_VEHICLE_GATE_WALL_H__

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace EmpiresVehicleGateWall
{

constexpr float kDefaultPartialDeadEndProbeHU = 550.0f;
constexpr float kDefaultUnreachableGoalTtlSec = 45.0f;
constexpr float kVehicleWallMinHeightHU = 18.0f;
constexpr float kPointQuantizeCellHU = 256.0f;
constexpr int kMaxTeams = 4;
constexpr int kMaxUnreachableFlagSlots = 16;
constexpr int kMaxUnreachablePointSlots = 16;
constexpr int kVehicleUnreachableTeamThreshold = 2;

// Both func_vehicleclip and func_clip_vphysics (e.g. emp_dmz_b1 tunnel_vphysics_clip,
// emp_duststorm, emp_slaughtered) block VPhysics vehicles.
inline bool IsVehicleClipClassName(const char* className)
{
	if (className == nullptr || className[0] == '\0')
		return false;
	return std::strcmp(className, "func_vehicleclip") == 0 ||
		std::strcmp(className, "func_clip_vphysics") == 0;
}

// Binary-verified active clip contract:
// - func_vehicleclip: requires solid != SOLID_NONE and (solidFlags & FSOLID_NOT_SOLID) == 0.
// - func_clip_vphysics (CFuncVPhysicsClip::Spawn @ 0x5d6460): sets SOLID_VPHYSICS AND
//   FSOLID_NOT_SOLID (0x4) on spawn, toggling VPhysics collision via m_bDisabled (+0x358).
//   Empty filterName means all dynamic VPhysics objects (including all CEmpTank vehicles) collide.
inline bool IsActiveVehicleClipEntity(const char* className, bool solidNotNone, bool hasNotSolidFlag,
	bool disabledKnown, bool disabledVal, const char* filterName)
{
	if (className == nullptr || !solidNotNone)
		return false;
	if (std::strcmp(className, "func_vehicleclip") == 0)
		return !hasNotSolidFlag;
	if (std::strcmp(className, "func_clip_vphysics") == 0)
	{
		if (disabledKnown && disabledVal)
			return false;
		if (filterName != nullptr && filterName[0] != '\0')
			return false;
		return true;
	}
	return false;
}

// Thin dynamic obstacles that can slice across large (500..1250 HU) CNavAreas without
// overlapping area->GetCenter(), so BuildVehiclePath must also test them on portal-crossing
// edges (just like func_vehicleclip).
inline bool IsThinVehicleEdgeBarrier(bool isMovableGate, bool isEngineerWall, bool isBuiltMapModel,
	bool solid, float wallHeight, bool wallDetourCvar)
{
	if (!solid)
		return false;
	if (isMovableGate || isBuiltMapModel)
		return true;
	if (isEngineerWall)
		return wallDetourCvar && wallHeight > kVehicleWallMinHeightHU;
	return false;
}

// Computes a short local probe segment starting at the partial-path frontier `near` in the
// direction of `goal` (clamped to maxProbeHU, default 550 HU). Testing only this local probe
// against edge barriers distinguishes a frontier pressed right against a closed door / wall
// (e.g. emp_dmz_b1 door_tunnel2_east at x=3872 blocking midflag at x=0) from an open cliff
// or elevation plateau where allowPartial is legitimately useful.
inline bool ComputePartialDeadEndProbe(float nearX, float nearY, float nearZ,
	float goalX, float goalY, float goalZ, float maxProbeHU,
	float& outEndX, float& outEndY, float& outEndZ)
{
	const float dx = goalX - nearX;
	const float dy = goalY - nearY;
	const float dist2D = std::hypot(dx, dy);
	if (dist2D < 1.0f || maxProbeHU <= 0.0f)
	{
		outEndX = nearX;
		outEndY = nearY;
		outEndZ = nearZ;
		return false;
	}
	const float step = (std::min)(dist2D, maxProbeHU);
	const float t = step / dist2D;
	outEndX = nearX + dx * t;
	outEndY = nearY + dy * t;
	outEndZ = nearZ + (goalZ - nearZ) * t;
	return true;
}

inline bool ShouldRejectBarrierDeadEndPartial(bool fullPath, bool allowPartial,
	bool localProbeBlockedByBarrier)
{
	return !fullPath && allowPartial && localProbeBlockedByBarrier;
}

// Never keep a stale route after a failed replan when a newly placed engineer wall,
// closed gate, quarantine, or blocked vehicle edge invalidates the previous route.
inline bool ShouldKeepPreviousRouteOnFailedReplan(bool keepRouteCvar, bool sameGoal,
	bool hasCombatTarget, std::size_t prevRouteSize, bool wallOrQuarantineInvalidated,
	bool routeHasBlockedEdge, bool routeHasWallAhead)
{
	if (!keepRouteCvar || !sameGoal || hasCombatTarget || prevRouteSize < 2u)
		return false;
	if (wallOrQuarantineInvalidated || routeHasBlockedEdge || routeHasWallAhead)
		return false;
	return true;
}

// Per-vehicle skip timer helper: when epochScoped is true (e.g. a flag or building skipped
// because a DMZ door or placed engineer wall blocked the route), any change in navWorldEpoch
// or blockGen (door opened / wall destroyed) clears the skip immediately.
inline bool IsEpochScopedSkipActive(float now, float skipUntil, bool epochScoped,
	std::uint64_t savedNavEpoch, unsigned savedBlockGen,
	std::uint64_t curNavEpoch, unsigned curBlockGen)
{
	if (now >= skipUntil)
		return false;
	if (epochScoped && (savedNavEpoch != curNavEpoch || savedBlockGen != curBlockGen))
		return false;
	return true;
}

// Team-shared, allocation-free, epoch-coupled cache of vehicle-unreachable flags and
// strategic goal coordinates. Any entry expires automatically on TTL OR immediately
// when navWorldEpoch or blockGen changes (e.g. player-capacity door opens or wall destroyed).
class VehicleUnreachableGoalCache
{
public:
	struct FlagSlot
	{
		int flagEnt = -1;
		std::uint64_t navWorldEpoch = 0u;
		unsigned blockGen = 0u;
		float expiresAt = 0.0f;
		int firstReporterVeh = -1;
		int hits = 0;
	};

	struct PointSlot
	{
		bool valid = false;
		int qx = 0;
		int qy = 0;
		std::uint64_t navWorldEpoch = 0u;
		unsigned blockGen = 0u;
		float expiresAt = 0.0f;
		int firstReporterVeh = -1;
		int hits = 0;
	};

	void Reset()
	{
		for (int t = 0; t < kMaxTeams; ++t)
		{
			for (int i = 0; i < kMaxUnreachableFlagSlots; ++i)
				m_flags[t][i] = FlagSlot();
			for (int i = 0; i < kMaxUnreachablePointSlots; ++i)
				m_points[t][i] = PointSlot();
		}
	}

	static int QuantizeCoord(float v)
	{
		return static_cast<int>(std::floor(v / kPointQuantizeCellHU));
	}

	void MarkFlagBlocked(int team, int flagEnt, std::uint64_t navWorldEpoch,
		unsigned blockGen, float now, int reporterVeh = -1,
		float ttlSec = kDefaultUnreachableGoalTtlSec)
	{
		if (team < 0 || team >= kMaxTeams || flagEnt <= 0 || ttlSec <= 0.0f)
			return;
		FlagSlot* slot = nullptr;
		for (int i = 0; i < kMaxUnreachableFlagSlots; ++i)
		{
			if (m_flags[team][i].flagEnt == flagEnt)
			{
				slot = &m_flags[team][i];
				break;
			}
		}
		if (slot != nullptr && now < slot->expiresAt &&
			slot->navWorldEpoch == navWorldEpoch && slot->blockGen == blockGen)
		{
			slot->expiresAt = now + ttlSec;
			if (reporterVeh <= 0 || reporterVeh != slot->firstReporterVeh)
			{
				slot->hits = (std::min)(slot->hits + 1, 8);
				if (slot->firstReporterVeh <= 0)
					slot->firstReporterVeh = reporterVeh;
			}
			return;
		}
		if (slot == nullptr)
		{
			for (int i = 0; i < kMaxUnreachableFlagSlots; ++i)
			{
				const FlagSlot& s = m_flags[team][i];
				if (s.flagEnt <= 0 || now >= s.expiresAt ||
					s.navWorldEpoch != navWorldEpoch || s.blockGen != blockGen)
				{
					slot = &m_flags[team][i];
					break;
				}
			}
		}
		if (slot == nullptr)
		{
			slot = &m_flags[team][0];
			for (int i = 1; i < kMaxUnreachableFlagSlots; ++i)
				if (m_flags[team][i].expiresAt < slot->expiresAt)
					slot = &m_flags[team][i];
		}
		slot->flagEnt = flagEnt;
		slot->navWorldEpoch = navWorldEpoch;
		slot->blockGen = blockGen;
		slot->expiresAt = now + ttlSec;
		slot->firstReporterVeh = reporterVeh;
		slot->hits = (reporterVeh > 0) ? 1 : kVehicleUnreachableTeamThreshold;
	}

	bool IsFlagBlocked(int team, int flagEnt, std::uint64_t navWorldEpoch,
		unsigned blockGen, float now, int queryVeh = -1) const
	{
		if (team < 0 || team >= kMaxTeams || flagEnt <= 0)
			return false;
		for (int i = 0; i < kMaxUnreachableFlagSlots; ++i)
		{
			const FlagSlot& s = m_flags[team][i];
			if (s.flagEnt == flagEnt && now < s.expiresAt &&
				s.navWorldEpoch == navWorldEpoch && s.blockGen == blockGen)
			{
				if (s.hits >= kVehicleUnreachableTeamThreshold ||
					(queryVeh > 0 && s.firstReporterVeh == queryVeh))
					return true;
			}
		}
		return false;
	}

	void MarkPointBlocked(int team, float x, float y, std::uint64_t navWorldEpoch,
		unsigned blockGen, float now, int reporterVeh = -1,
		float ttlSec = kDefaultUnreachableGoalTtlSec)
	{
		if (team < 0 || team >= kMaxTeams || ttlSec <= 0.0f)
			return;
		const int qx = QuantizeCoord(x);
		const int qy = QuantizeCoord(y);
		PointSlot* slot = nullptr;
		for (int i = 0; i < kMaxUnreachablePointSlots; ++i)
		{
			if (m_points[team][i].valid && m_points[team][i].qx == qx && m_points[team][i].qy == qy)
			{
				slot = &m_points[team][i];
				break;
			}
		}
		if (slot != nullptr && now < slot->expiresAt &&
			slot->navWorldEpoch == navWorldEpoch && slot->blockGen == blockGen)
		{
			slot->expiresAt = now + ttlSec;
			if (reporterVeh <= 0 || reporterVeh != slot->firstReporterVeh)
			{
				slot->hits = (std::min)(slot->hits + 1, 8);
				if (slot->firstReporterVeh <= 0)
					slot->firstReporterVeh = reporterVeh;
			}
			return;
		}
		if (slot == nullptr)
		{
			for (int i = 0; i < kMaxUnreachablePointSlots; ++i)
			{
				const PointSlot& s = m_points[team][i];
				if (!s.valid || now >= s.expiresAt ||
					s.navWorldEpoch != navWorldEpoch || s.blockGen != blockGen)
				{
					slot = &m_points[team][i];
					break;
				}
			}
		}
		if (slot == nullptr)
		{
			slot = &m_points[team][0];
			for (int i = 1; i < kMaxUnreachablePointSlots; ++i)
				if (m_points[team][i].expiresAt < slot->expiresAt)
					slot = &m_points[team][i];
		}
		slot->valid = true;
		slot->qx = qx;
		slot->qy = qy;
		slot->navWorldEpoch = navWorldEpoch;
		slot->blockGen = blockGen;
		slot->expiresAt = now + ttlSec;
		slot->firstReporterVeh = reporterVeh;
		slot->hits = (reporterVeh > 0) ? 1 : kVehicleUnreachableTeamThreshold;
	}

	bool IsPointBlocked(int team, float x, float y, std::uint64_t navWorldEpoch,
		unsigned blockGen, float now, int queryVeh = -1) const
	{
		if (team < 0 || team >= kMaxTeams)
			return false;
		const int qx = QuantizeCoord(x);
		const int qy = QuantizeCoord(y);
		for (int i = 0; i < kMaxUnreachablePointSlots; ++i)
		{
			const PointSlot& s = m_points[team][i];
			if (!s.valid || now >= s.expiresAt ||
				s.navWorldEpoch != navWorldEpoch || s.blockGen != blockGen)
				continue;
			if (std::abs(s.qx - qx) <= 1 && std::abs(s.qy - qy) <= 1 &&
				(s.hits >= kVehicleUnreachableTeamThreshold ||
				 (queryVeh > 0 && s.firstReporterVeh == queryVeh)))
				return true;
		}
		return false;
	}

private:
	FlagSlot m_flags[kMaxTeams][kMaxUnreachableFlagSlots];
	PointSlot m_points[kMaxTeams][kMaxUnreachablePointSlots];
};

} // namespace EmpiresVehicleGateWall

#endif // __BOT_EMPIRES_VEHICLE_GATE_WALL_H__
