#ifndef RCBOT_EMPIRES_ENGINEER_SURFACE_H
#define RCBOT_EMPIRES_ENGINEER_SURFACE_H

// Engine-free contract for Engineer building repair/build surface standpoints,
// local teammate spacing, OBB perimeter sector rotation, and fire-proof repair
// contact classification (Etappe B1).

#include "bot_empires_building_exit.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace EmpiresEngineerSurface
{
constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;

// Engineer kit PrimaryAttack traces 100 HU from the eye (server_srv.so 0x3cf110).
constexpr float kKitReach = 92.0f;
constexpr float kKitHitMaxDist = 98.0f;

// Teammate separation around a building perimeter (prevents 11-HU stacking & beam blocking).
constexpr float kMinTeammateSpacing = 96.0f;
constexpr float kTightTeammateSpacing = 86.0f;
constexpr float kLastResortTeammateSpacing = 52.0f;
constexpr float kPerimeterStationStep = 100.0f;

// Ground elevation & slope bounds for exterior stand spots (rejects +80 HU roof/strut edges
// like BE-Rax #195 z=336 over z=256).
constexpr float kMaxStandSpotRise = 52.0f;
constexpr float kMaxStandSpotDrop = 64.0f;
constexpr float kMinStandGroundNormalZ = 0.72f;

// Vehicle lane exclusions on VF (+X spawn/exit bay) and Repair Pad (+/-Y drive-through).
constexpr float kVfLaneHalfWidth = 240.0f;
constexpr float kVfLaneActiveHalfWidth = 280.0f;
constexpr float kVfLaneExtendX = 360.0f;
constexpr float kPadLaneHalfWidth = 220.0f;
constexpr float kPadLaneExtendY = 320.0f;

constexpr int kPerimeterFaceCount = 4;
constexpr int kSectorsPerFace = 4;
constexpr int kPerimeterSectorCount = kPerimeterFaceCount * kSectorsPerFace; // 16

enum class BuildingSurfaceKind
{
	Standard = 0,
	Barracks,
	VehicleFactory,
	RepairPad,
	MapObject,
};

struct Point3D
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

struct BuildingObb
{
	float originX = 0.0f;
	float originY = 0.0f;
	float originZ = 0.0f;
	float yawDeg = 0.0f;
	float minX = 0.0f;
	float minY = 0.0f;
	float minZ = 0.0f;
	float maxX = 0.0f;
	float maxY = 0.0f;
	float maxZ = 0.0f;
};

struct PerimeterLocation
{
	int face = -1;   // 0=+X, 1=+Y, 2=-X, 3=-Y
	int sector = -1; // 0..15 (face * 4 + sub)
};

struct SurfaceCandidate
{
	Point3D wallLocal{};
	Point3D wallWorld{};
	float normalLocalX = 0.0f;
	float normalLocalY = 0.0f;
	float normalWorldX = 0.0f;
	float normalWorldY = 0.0f;
	int face = 0;
	int sector = 0;
	bool isDirectProjection = false;
};

struct StandProbeResult
{
	bool valid = false;
	Point3D standPos{};
	Point3D aimPos{};
	float groundNormalZ = 1.0f;
	bool inWater = false;
	bool hitsBuilding = false;
};

struct StandSpotSelectionRequest
{
	BuildingObb obb{};
	BuildingSurfaceKind kind = BuildingSurfaceKind::Standard;
	Point3D approachPos{};
	float buildingBaseZ = 0.0f;
	bool vehicleActiveInLane = false;
	const Point3D* teammateSpots = nullptr;
	std::size_t teammateCount = 0;
	const Point3D* badSpots = nullptr;
	std::size_t badSpotCount = 0;
	std::uint32_t bannedSectorMask = 0;
	std::uint8_t bannedFaceMask = 0;
	int tieBreakParity = 0;
};

struct StandSpotSelectionResult
{
	bool found = false;
	Point3D standPos{};
	Point3D aimPos{};
	int face = -1;
	int sector = -1;
	float approachDist2D = 0.0f;
	float minTeammateDist2D = 1.0e9f;
	int passUsed = -1;
};

enum class RepairProgressVerdict
{
	Continue = 0,
	ActiveRepairUnderFire,
	IneffectiveBeamStall,
};

struct RepairContactObservation
{
	bool healthIncreased = false;
	bool buildingTookDamage = false;
	bool currentRayHitsBuilding = false;
	int firingFrames = 0;
	int directHitFrames = 0;
	int clipDropCount = 0;
	int lowClipHitFrames = 0;
	int currentClip = -1;
	bool deadlineReached = false;
	float elapsedNoGainSeconds = 0.0f;
};

inline float ClampFloat(float v, float lo, float hi)
{
	if (v < lo)
		return lo;
	if (v > hi)
		return hi;
	return v;
}

inline float Dist2D(const Point3D& a, const Point3D& b)
{
	const float dx = a.x - b.x;
	const float dy = a.y - b.y;
	return std::sqrt(dx * dx + dy * dy);
}

inline BuildingSurfaceKind ClassifyBuildingSurfaceKind(const char* className)
{
	if (className == nullptr)
		return BuildingSurfaceKind::Standard;
	if (std::strcmp(className, "emp_eng_map_brush") == 0 ||
		std::strcmp(className, "emp_eng_map_model") == 0)
		return BuildingSurfaceKind::MapObject;
	if (std::strcmp(className, "emp_building_barracks") == 0 ||
		std::strcmp(className, "emp_building_nf_barracks") == 0 ||
		std::strcmp(className, "emp_building_imp_barracks") == 0)
		return BuildingSurfaceKind::Barracks;
	if (std::strcmp(className, "emp_building_vehiclefactory") == 0 ||
		std::strcmp(className, "emp_building_nf_vehiclefactory") == 0 ||
		std::strcmp(className, "emp_building_imp_vehiclefactory") == 0)
		return BuildingSurfaceKind::VehicleFactory;
	if (std::strcmp(className, "emp_building_repairstation") == 0 ||
		std::strcmp(className, "emp_building_nf_repairstation") == 0 ||
		std::strcmp(className, "emp_building_imp_repairstation") == 0)
		return BuildingSurfaceKind::RepairPad;
	return BuildingSurfaceKind::Standard;
}

inline Point3D WorldToLocal(const BuildingObb& obb, const Point3D& world)
{
	const float rad = obb.yawDeg * kDegToRad;
	const float c = std::cos(rad);
	const float s = std::sin(rad);
	const float dx = world.x - obb.originX;
	const float dy = world.y - obb.originY;
	Point3D local;
	local.x = dx * c + dy * s;
	local.y = -dx * s + dy * c;
	local.z = world.z - obb.originZ;
	return local;
}

inline Point3D LocalToWorld(const BuildingObb& obb, const Point3D& local)
{
	const float rad = obb.yawDeg * kDegToRad;
	const float c = std::cos(rad);
	const float s = std::sin(rad);
	Point3D world;
	world.x = obb.originX + local.x * c - local.y * s;
	world.y = obb.originY + local.x * s + local.y * c;
	world.z = obb.originZ + local.z;
	return world;
}

inline void LocalDirToWorld(const BuildingObb& obb, float lx, float ly, float& wx, float& wy)
{
	const float rad = obb.yawDeg * kDegToRad;
	const float c = std::cos(rad);
	const float s = std::sin(rad);
	wx = lx * c - ly * s;
	wy = lx * s + ly * c;
}

inline Point3D ClosestPointOnObbWorld(const BuildingObb& obb, const Point3D& world)
{
	const Point3D l = WorldToLocal(obb, world);
	Point3D clamped;
	clamped.x = ClampFloat(l.x, obb.minX, obb.maxX);
	clamped.y = ClampFloat(l.y, obb.minY, obb.maxY);
	clamped.z = ClampFloat(l.z, obb.minZ, obb.maxZ);
	return LocalToWorld(obb, clamped);
}

inline bool IsInsideBuildingFootprint(const BuildingObb& obb, const Point3D& world, float padXY = 16.0f)
{
	const Point3D l = WorldToLocal(obb, world);
	return l.x > obb.minX - padXY && l.x < obb.maxX + padXY &&
		l.y > obb.minY - padXY && l.y < obb.maxY + padXY &&
		l.z > obb.minZ - 72.0f && l.z < obb.maxZ;
}

// Excludes VF vehicle spawn/exit bay (+X ramp mouth) unconditionally so engineers never block
// vehicle purchases or get crushed on spawn, and excludes Repair Pad drive-through (+/-Y) when
// a vehicle is actively using or approaching the pad.
inline bool IsInVehicleLaneExclusion(BuildingSurfaceKind kind, const BuildingObb& obb,
	const Point3D& worldPoint, bool vehicleActiveInLane)
{
	const Point3D l = WorldToLocal(obb, worldPoint);
	if (kind == BuildingSurfaceKind::VehicleFactory)
	{
		// Inside the VF spawn/exit hall is always forbidden.
		if (l.x > obb.minX - 16.0f && l.x < obb.maxX + 16.0f &&
			l.y > obb.minY - 16.0f && l.y < obb.maxY + 16.0f)
			return true;
		// Front vehicle ramp exit corridor along local +X.
		const float halfW = vehicleActiveInLane ? kVfLaneActiveHalfWidth : kVfLaneHalfWidth;
		if (l.x >= obb.maxX - 40.0f && l.x <= obb.maxX + kVfLaneExtendX &&
			std::fabs(l.y) <= halfW)
			return true;
		return false;
	}
	if (kind == BuildingSurfaceKind::RepairPad && vehicleActiveInLane)
	{
		if (std::fabs(l.x) <= kPadLaneHalfWidth &&
			((l.y >= obb.maxY - 32.0f && l.y <= obb.maxY + kPadLaneExtendY) ||
			 (l.y <= obb.minY + 32.0f && l.y >= obb.minY - kPadLaneExtendY)))
			return true;
	}
	return false;
}

inline bool IsStandElevationValidForSpan(BuildingSurfaceKind kind, float buildingMinZ, float buildingMaxZ,
	float groundZ, float groundNormalZ, bool inWater)
{
	if (inWater || groundNormalZ < kMinStandGroundNormalZ)
		return false;
	if (kind == BuildingSurfaceKind::MapObject)
	{
		const float loZ = (std::min)(buildingMinZ, buildingMaxZ);
		const float hiZ = (std::max)(buildingMinZ, buildingMaxZ);
		return groundZ >= loZ - 96.0f && groundZ <= hiZ + 64.0f;
	}
	const float dz = groundZ - buildingMinZ;
	return dz >= -kMaxStandSpotDrop && dz <= kMaxStandSpotRise;
}

inline bool IsStandElevationValid(BuildingSurfaceKind kind, float buildingBaseZ,
	float groundZ, float groundNormalZ, bool inWater)
{
	return IsStandElevationValidForSpan(kind, buildingBaseZ, buildingBaseZ,
		groundZ, groundNormalZ, inWater);
}

inline PerimeterLocation ClassifyPerimeterLocation(const BuildingObb& obb, const Point3D& worldPos)
{
	PerimeterLocation loc;
	const Point3D l = WorldToLocal(obb, worldPos);
	const float cx = 0.5f * (obb.minX + obb.maxX);
	const float cy = 0.5f * (obb.minY + obb.maxY);
	const float hx = (std::max)(1.0f, 0.5f * (obb.maxX - obb.minX));
	const float hy = (std::max)(1.0f, 0.5f * (obb.maxY - obb.minY));
	const float nx = (l.x - cx) / hx;
	const float ny = (l.y - cy) / hy;
	float u = 0.5f;
	if (std::fabs(nx) >= std::fabs(ny))
	{
		if (nx >= 0.0f)
		{
			loc.face = 0; // +X
			u = ClampFloat((l.y - obb.minY) / (std::max)(1.0f, obb.maxY - obb.minY), 0.0f, 0.9999f);
		}
		else
		{
			loc.face = 2; // -X
			u = ClampFloat((obb.maxY - l.y) / (std::max)(1.0f, obb.maxY - obb.minY), 0.0f, 0.9999f);
		}
	}
	else
	{
		if (ny >= 0.0f)
		{
			loc.face = 1; // +Y
			u = ClampFloat((obb.maxX - l.x) / (std::max)(1.0f, obb.maxX - obb.minX), 0.0f, 0.9999f);
		}
		else
		{
			loc.face = 3; // -Y
			u = ClampFloat((l.x - obb.minX) / (std::max)(1.0f, obb.maxX - obb.minX), 0.0f, 0.9999f);
		}
	}
	int sub = static_cast<int>(u * static_cast<float>(kSectorsPerFace));
	if (sub < 0)
		sub = 0;
	if (sub >= kSectorsPerFace)
		sub = kSectorsPerFace - 1;
	loc.sector = loc.face * kSectorsPerFace + sub;
	return loc;
}

inline void BanFailedSector(const BuildingObb& obb, const Point3D& failedPos,
	std::uint32_t& bannedSectorMask, std::uint8_t& bannedFaceMask)
{
	const PerimeterLocation loc = ClassifyPerimeterLocation(obb, failedPos);
	if (loc.sector >= 0 && loc.sector < kPerimeterSectorCount)
		bannedSectorMask |= (1u << static_cast<unsigned>(loc.sector));
	if (loc.face >= 0 && loc.face < kPerimeterFaceCount)
	{
		bannedFaceMask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(loc.face));
		// On compact buildings (< 320 HU edge length), ban the entire face's sectors so
		// rotation never picks another point on the same short blocked edge.
		const float edgeLen = (loc.face == 0 || loc.face == 2) ?
			(obb.maxY - obb.minY) : (obb.maxX - obb.minX);
		if (edgeLen < 320.0f)
		{
			for (int s = 0; s < kSectorsPerFace; ++s)
				bannedSectorMask |= (1u << static_cast<unsigned>(loc.face * kSectorsPerFace + s));
		}
	}
}

inline void GeneratePerimeterCandidates(const BuildingObb& obb, const Point3D& approachPos,
	std::vector<SurfaceCandidate>& out)
{
	out.clear();
	const Point3D localApproach = WorldToLocal(obb, approachPos);
	const float baseLocalZ = 0.0f;

	auto addCandidate = [&](int face, float lx, float ly, float nlx, float nly, bool direct) {
		for (const SurfaceCandidate& existing : out)
		{
			if (existing.face == face)
			{
				const float dx = existing.wallLocal.x - lx;
				const float dy = existing.wallLocal.y - ly;
				if (dx * dx + dy * dy < 24.0f * 24.0f)
					return;
			}
		}
		SurfaceCandidate c;
		c.wallLocal = { lx, ly, baseLocalZ };
		c.wallWorld = LocalToWorld(obb, c.wallLocal);
		c.normalLocalX = nlx;
		c.normalLocalY = nly;
		LocalDirToWorld(obb, nlx, nly, c.normalWorldX, c.normalWorldY);
		c.face = face;
		// Classify sector using a point slightly outside this wall face so corners resolve to `face`.
		const Point3D outsideWorld = LocalToWorld(obb, { lx + nlx * 24.0f, ly + nly * 24.0f, baseLocalZ });
		const PerimeterLocation loc = ClassifyPerimeterLocation(obb, outsideWorld);
		c.sector = (loc.face == face && loc.sector >= 0) ? loc.sector : (face * kSectorsPerFace);
		c.isDirectProjection = direct;
		out.push_back(c);
	};

	const float lenX = (std::max)(8.0f, obb.maxX - obb.minX);
	const float lenY = (std::max)(8.0f, obb.maxY - obb.minY);
	const float marginX = (std::min)(24.0f, lenX * 0.25f);
	const float marginY = (std::min)(24.0f, lenY * 0.25f);

	for (int face = 0; face < kPerimeterFaceCount; ++face)
	{
		const bool xFixed = (face == 0 || face == 2);
		const float fixedCoord = (face == 0) ? obb.maxX :
			(face == 1) ? obb.maxY :
			(face == 2) ? obb.minX : obb.minY;
		const float nlx = (face == 0) ? 1.0f : (face == 2 ? -1.0f : 0.0f);
		const float nly = (face == 1) ? 1.0f : (face == 3 ? -1.0f : 0.0f);
		const float spanMin = xFixed ? (obb.minY + marginY) : (obb.minX + marginX);
		const float spanMax = xFixed ? (obb.maxY - marginY) : (obb.maxX - marginX);
		const float spanLen = (std::max)(0.0f, spanMax - spanMin);
		const float projCoord = ClampFloat(xFixed ? localApproach.y : localApproach.x, spanMin, spanMax);

		auto emitAt = [&](float tCoord, bool direct) {
			if (xFixed)
				addCandidate(face, fixedCoord, tCoord, nlx, nly, direct);
			else
				addCandidate(face, tCoord, fixedCoord, nlx, nly, direct);
		};

		// 1. Exact straight-to-nearest orthogonal projection onto this OBB face.
		emitAt(projCoord, true);

		// 2. Symmetric neighbor offsets (+/-100, +/-200, +/-300 HU) around the projection so
		//    multiple engineers from the same direction fan out locally by >= 96 HU without
		//    walking around the building.
		for (int k = 1; k <= 4; ++k)
		{
			const float delta = static_cast<float>(k) * kPerimeterStationStep;
			if (projCoord + delta <= spanMax + 1.0f)
				emitAt(ClampFloat(projCoord + delta, spanMin, spanMax), false);
			if (projCoord - delta >= spanMin - 1.0f)
				emitAt(ClampFloat(projCoord - delta, spanMin, spanMax), false);
		}

		// 3. Even coverage across the full face so sector/edge rotation always finds free slots.
		int gridSteps = static_cast<int>(std::ceil(spanLen / kPerimeterStationStep));
		if (gridSteps < 2)
			gridSteps = 2;
		if (gridSteps > 16)
			gridSteps = 16;
		for (int g = 0; g <= gridSteps; ++g)
		{
			const float frac = static_cast<float>(g) / static_cast<float>(gridSteps);
			emitAt(spanMin + spanLen * frac, false);
		}
	}
}

template <typename ProbeFn>
inline StandSpotSelectionResult SelectBestSurfaceStandSpot(
	const StandSpotSelectionRequest& req, ProbeFn&& probe)
{
	StandSpotSelectionResult best;
	std::vector<SurfaceCandidate> candidates;
	GeneratePerimeterCandidates(req.obb, req.approachPos, candidates);

	struct EvaluatedCandidate
	{
		SurfaceCandidate cand{};
		StandProbeResult probe{};
		float minTeammateDist = 1.0e9f;
		bool hitsBadSpot = false;
		bool inVehicleLane = false;
		bool elevationValid = false;
	};
	std::vector<EvaluatedCandidate> evaluated;
	evaluated.reserve(candidates.size());

	for (const SurfaceCandidate& cand : candidates)
	{
		EvaluatedCandidate ev;
		ev.cand = cand;
		// Quick pre-filter: if the wall point + nominal 32-HU offset is already in the
		// forbidden VF/Pad vehicle lane, skip probing.
		const Point3D approxStand = {
			cand.wallWorld.x + cand.normalWorldX * 32.0f,
			cand.wallWorld.y + cand.normalWorldY * 32.0f,
			req.buildingBaseZ
		};
		if (IsInVehicleLaneExclusion(req.kind, req.obb, approxStand, req.vehicleActiveInLane))
			continue;

		ev.probe = probe(cand);
		if (!ev.probe.valid || !ev.probe.hitsBuilding)
			continue;
		if (IsInVehicleLaneExclusion(req.kind, req.obb, ev.probe.standPos, req.vehicleActiveInLane))
			continue;
		if (req.kind != BuildingSurfaceKind::MapObject &&
			IsInsideBuildingFootprint(req.obb, ev.probe.standPos, 16.0f))
			continue;
		ev.elevationValid = IsStandElevationValidForSpan(
			req.kind, req.buildingBaseZ, req.obb.originZ + req.obb.maxZ,
			ev.probe.standPos.z, ev.probe.groundNormalZ, ev.probe.inWater);
		if (!ev.elevationValid)
			continue;

		if (req.teammateSpots != nullptr)
		{
			for (std::size_t i = 0; i < req.teammateCount; ++i)
			{
				const float d = Dist2D(ev.probe.standPos, req.teammateSpots[i]);
				if (d < ev.minTeammateDist)
					ev.minTeammateDist = d;
			}
		}
		if (req.badSpots != nullptr)
		{
			for (std::size_t i = 0; i < req.badSpotCount; ++i)
			{
				if (Dist2D(ev.probe.standPos, req.badSpots[i]) < 150.0f)
				{
					ev.hitsBadSpot = true;
					break;
				}
			}
		}
		evaluated.push_back(ev);
	}

	// Pass 0: unbanned face & sector, >= 96 HU teammate spacing, no bad spots.
	// Pass 1: relax bannedFaceMask (still respect bannedSectorMask & badSpots & >= 96 HU spacing).
	// Pass 2: relax teammate spacing to >= 86 HU (still respect bannedSectorMask & badSpots).
	// Pass 3: last-resort >= 52 HU spacing (compact turret with 4+ helpers), still respect bannedSectorMask.
	const float spacingCaps[4] = {
		kMinTeammateSpacing,
		kMinTeammateSpacing,
		kTightTeammateSpacing,
		kLastResortTeammateSpacing
	};
	const bool enforceBannedFace[4] = { true, false, false, false };

	for (int pass = 0; pass < 4; ++pass)
	{
		float bestScore = (std::numeric_limits<float>::max)();
		const EvaluatedCandidate* bestEv = nullptr;
		for (std::size_t idx = 0; idx < evaluated.size(); ++idx)
		{
			const EvaluatedCandidate& ev = evaluated[idx];
			if (ev.hitsBadSpot)
				continue;
			const bool sectorBanned = ev.cand.sector >= 0 && ev.cand.sector < kPerimeterSectorCount &&
				((req.bannedSectorMask & (1u << static_cast<unsigned>(ev.cand.sector))) != 0u);
			if (sectorBanned)
				continue;
			const bool faceBanned = ev.cand.face >= 0 && ev.cand.face < kPerimeterFaceCount &&
				((req.bannedFaceMask & static_cast<std::uint8_t>(1u << static_cast<unsigned>(ev.cand.face))) != 0u);
			if (enforceBannedFace[pass] && faceBanned)
				continue;
			if (ev.minTeammateDist < spacingCaps[pass])
				continue;

			const float dist = Dist2D(req.approachPos, ev.probe.standPos);
			const float dz = std::fabs(ev.probe.standPos.z - req.buildingBaseZ);
			float score = dist;
			// Gentle preference for ground-level spots over mild slopes within the allowed dz window.
			if (dz > 20.0f)
				score += (dz - 20.0f) * 1.5f;
			// Prefer unbanned faces even in fallback passes.
			if (faceBanned)
				score += 400.0f;
			// Gentle extra breathing room when just above the 96 HU threshold.
			if (ev.minTeammateDist < 128.0f)
				score += (128.0f - ev.minTeammateDist) * 0.25f;
			// Deterministic slight tie-break so two bots from the exact same origin pick opposite sides.
			const float parityBias = ((static_cast<int>(idx) + req.tieBreakParity) & 1) ? 0.5f : 0.0f;
			score += parityBias;

			if (score < bestScore)
			{
				bestScore = score;
				bestEv = &ev;
			}
		}
		if (bestEv != nullptr)
		{
			best.found = true;
			best.standPos = bestEv->probe.standPos;
			best.aimPos = bestEv->probe.aimPos;
			best.face = bestEv->cand.face;
			best.sector = bestEv->cand.sector;
			best.approachDist2D = Dist2D(req.approachPos, bestEv->probe.standPos);
			best.minTeammateDist2D = bestEv->minTeammateDist;
			best.passUsed = pass;
			return best;
		}
	}

	return best;
}

// Fire-proof repair contact classifier: distinguishes genuine active building repair under
// offsetting enemy fire (kit hits building AND consumes clip charge) from an ineffective beam
// (blocked by teammate/world, out of range, or kit not discharging).
inline RepairProgressVerdict EvaluateRepairContact(const RepairContactObservation& obs)
{
	if (obs.healthIncreased)
		return RepairProgressVerdict::Continue;

	const bool raySolid = obs.currentRayHitsBuilding &&
		obs.firingFrames > 0 &&
		obs.directHitFrames * 2 >= obs.firingFrames;
	const bool chargeSpent = obs.clipDropCount > 0 ||
		(obs.lowClipHitFrames >= 25 && obs.currentClip >= 0 && obs.currentClip <= 2);
	const bool verifiedContact = raySolid && chargeSpent;

	if (verifiedContact)
	{
		if (obs.deadlineReached || obs.elapsedNoGainSeconds >= 5.0f)
			return RepairProgressVerdict::ActiveRepairUnderFire;
		return RepairProgressVerdict::Continue;
	}

	// Fast-fail a clearly dead beam (e.g., 5+ s firing with zero building hits and zero clip spent),
	// or fail when the repair window deadline expires without verified building contact.
	if (obs.deadlineReached ||
		(obs.elapsedNoGainSeconds >= 5.0f && obs.firingFrames >= 45 &&
		 obs.directHitFrames == 0 && obs.clipDropCount == 0))
	{
		return RepairProgressVerdict::IneffectiveBeamStall;
	}

	return RepairProgressVerdict::Continue;
}

// ============================================================================
// Etappe B1 (3/3): Under-Fire Building Cover Relocation
// Tier A: Walkable protective interior for built friendly Barracks (using
//         EmpiresBuildingExit external doorway anchor + verified hull waypoints
//         + verified interior wall/baffle/ceiling aim).
// Tier B: Leeward exterior backside for solid buildings & Vehicle Factory
//         (strictly outside VF spawn/exit hall & ramp lane, with neighbor spacing).
// ============================================================================

constexpr int kMaxInteriorWaypoints = 3;
constexpr int kMaxInteriorCandidates = 20;
constexpr float kCoverRelocationBuildingDist = 750.0f;
constexpr float kCoverHysteresisSeconds = 6.0f;
constexpr float kCoverThreatMemorySeconds = 8.0f;

enum class CoverShelterKind : std::uint8_t
{
	None = 0,
	BarracksInterior,
	LeewardExterior,
};

struct CoverTriggerInput
{
	bool alive = true;
	int health = 100;
	int maxHealth = 100;
	bool buildingAssigned = false;
	bool repairActionActive = false;
	float distToBuilding2D = 0.0f;
	bool tookRecentDamage = false;
	bool directEnemyLos = false;
	bool currentlyShielded = false;
	bool alreadySprintingToCover = false;
	bool hasThreatOrigin = false;
	float threatDist2D = 1.0e9f;
	bool hasReachableShelter = false;
};

struct CoverTriggerDecision
{
	bool triggerRelocation = false;
	bool suppressGenericCover = false;
};

inline CoverTriggerDecision EvaluateBuildingCoverTrigger(const CoverTriggerInput& in)
{
	CoverTriggerDecision out;
	if (!in.alive || (!in.buildingAssigned && !in.repairActionActive))
		return out;

	const bool nearBuilding = in.distToBuilding2D <= kCoverRelocationBuildingDist;
	const bool underThreat = in.hasThreatOrigin && (in.tookRecentDamage || in.directEnemyLos);

	// Already sprinting into a verified shelter at the target building: keep going unless
	// critically near death (< 20 HP).
	if (in.alreadySprintingToCover)
	{
		out.suppressGenericCover = (in.health >= 20);
		return out;
	}

	// Already inside/behind a verified shelter with blocked enemy sightline: hold cover and
	// keep repairing (unless enemy is right on top of us or we are critically low HP).
	if (in.currentlyShielded && !in.directEnemyLos)
	{
		if (in.health >= 35 && in.threatDist2D >= 450.0f)
			out.suppressGenericCover = true;
		return out;
	}

	// Exposed under fire near/at the target building with a verified shelter available:
	// relocate via sprint within BUILD_ASSIGNMENT instead of being torn away by generic COVER.
	if (underThreat && nearBuilding && in.hasReachableShelter)
	{
		const bool criticalPointBlank = (in.health < 40 && in.threatDist2D < 260.0f);
		const bool enoughHpToSprint = (in.health >= 25) || (in.health >= 15 && in.distToBuilding2D <= 350.0f);
		if (!criticalPointBlank && enoughHpToSprint)
		{
			out.triggerRelocation = true;
			out.suppressGenericCover = true;
			return out;
		}
	}

	return out;
}

// A shelter spot this close is the one the engineer already works from.
constexpr float kShelterSameSpotDist2D = 68.0f;
constexpr float kShelterExactDist2D = 24.0f;
constexpr float kShelterSettleSeconds = 4.0f;

struct ShelterRelocationInput
{
	bool settled = false;         // works from a shelter of this building right now
	bool holdActive = false;      // kCoverHysteresisSeconds since the last shelter decision
	bool hurt = false;            // took a hit (false: only sees the enemy)
	bool shelterShielded = false; // chosen spot is trace-verified against the threat
	float shelterDist2D = 0.0f;   // bot -> chosen spot
};

// Palmbay 20261227-213846: a visible enemy restarted the sprint every 0.5 s to a "new" spot within the
// arrival radius, so the repair was cancelled 17 times without a step. Only leave the work for a spot
// that is really somewhere else and really better.
inline bool ShouldHoldShelter(const ShelterRelocationInput& in)
{
	return in.holdActive && !in.hurt;
}

inline bool ShouldRelocateToShelter(const ShelterRelocationInput& in)
{
	if (ShouldHoldShelter(in) || in.shelterDist2D <= kShelterExactDist2D)
		return false;
	if (in.settled || !in.shelterShielded)
	{
		if (in.shelterDist2D <= kShelterSameSpotDist2D)
			return false;
	}
	return !in.settled || in.shelterShielded;
}

// Stopping up to 68 HU short left the engineer in the enemy's sight beside the verified spot. Walk on
// while exposed, but accept the place after kShelterSettleSeconds (teammate or prop on the spot).
inline bool HasArrivedAtShelter(float distToShelter2D, bool shieldedHere, float sprintSeconds)
{
	if (distToShelter2D > kShelterSameSpotDist2D)
		return false;
	return distToShelter2D <= kShelterExactDist2D || shieldedHere || sprintSeconds >= kShelterSettleSeconds;
}

inline EmpiresBuildingExit::BarracksObb ToBarracksExitObb(const BuildingObb& obb, int team, int entIndex)
{
	EmpiresBuildingExit::BarracksObb b;
	b.originX = obb.originX;
	b.originY = obb.originY;
	b.originZ = obb.originZ;
	b.yawDeg = obb.yawDeg;
	b.minX = obb.minX;
	b.minY = obb.minY;
	b.minZ = obb.minZ;
	b.maxX = obb.maxX;
	b.maxY = obb.maxY;
	b.maxZ = obb.maxZ;
	b.team = team;
	b.entIndex = entIndex;
	return b;
}

struct BarracksInteriorCandidate
{
	int doorSideIndex = 0; // 0=+X, 1=-X, 2=+Y, 3=-Y (matches EmpiresBuildingExit)
	Point3D doorAnchor{};  // external anchor +64 HU outside OBB face (for A* NavMesh routing)
	float doorOutwardX = 0.0f;
	float doorOutwardY = 0.0f;
	int interiorWaypointCount = 0; // 1..kMaxInteriorWaypoints; last is sheltered repair spot
	Point3D interiorWaypoints[kMaxInteriorWaypoints]{};
};

struct InteriorSpotProbe
{
	bool groundValid = false;
	float floorZ = 0.0f;
	bool hullClear = false;
	bool shieldedFromThreat = false;
	bool hasSolidInteriorAim = false;
	Point3D interiorAimPos{};
};

struct LeewardProbeResult
{
	StandProbeResult stand{};
	bool shieldedFromThreat = false;
};

struct ShelterResolutionRequest
{
	BuildingObb obb{};
	BuildingSurfaceKind kind = BuildingSurfaceKind::Standard;
	int botTeam = -1;
	int buildingTeam = -1;
	int buildingEntIndex = -1;
	bool buildingFullyBuilt = false;
	bool botAlreadyInsideBarracks = false;
	float buildingBaseZ = 0.0f;
	Point3D approachPos{};
	Point3D threatPos{};
	bool vehicleActiveInLane = false;
	const Point3D* teammateSpots = nullptr;
	std::size_t teammateCount = 0;
	const Point3D* badSpots = nullptr;
	std::size_t badSpotCount = 0;
	std::uint32_t bannedSectorMask = 0;
	int tieBreakParity = 0;
};

struct ShelterResolutionResult
{
	bool found = false;
	CoverShelterKind kind = CoverShelterKind::None;
	int doorSideIndex = -1;
	Point3D doorAnchor{};
	int interiorWaypointCount = 0;
	Point3D interiorWaypoints[kMaxInteriorWaypoints]{};
	Point3D shelterSpot{};
	Point3D shelterAim{};
	int leewardFace = -1;
	int leewardSector = -1;
	float travelDist2D = 0.0f;
	bool shieldedFromThreat = false;
};

// Pure interior aim ray selector: evaluates candidate rays from an interior barracks eye
// position and picks the closest solid interior wall/baffle/ceiling hit (hit == building,
// strictly <= kKitReach), never accepting rays passing through open doorways into empty air.
struct InteriorAimRayProbe
{
	bool hitsBuilding = false;  // unobstructed MASK_SHOT ray literally hits building entity
	bool isFloorHit = false;    // wall/baffle/ceiling hits preferred over floor hits
	float hitDist = 1.0e9f;
	Point3D aimPos{};
};

inline bool SelectBestInteriorAimRay(const InteriorAimRayProbe* probes, std::size_t count,
	Point3D& outAimPos)
{
	float bestScore = (std::numeric_limits<float>::max)();
	bool found = false;
	for (std::size_t i = 0; i < count; ++i)
	{
		const InteriorAimRayProbe& p = probes[i];
		if (!p.hitsBuilding || p.hitDist <= 0.5f || p.hitDist > kKitReach)
			continue;
		const float score = p.hitDist + (p.isFloorHit ? 40.0f : 0.0f);
		if (score < bestScore)
		{
			bestScore = score;
			outAimPos = p.aimPos;
			found = true;
		}
	}
	return found;
}

// Generates deterministic doorway-entry -> sheltered-interior candidates for a friendly
// built barracks, matching the NF/BE doorway and interior baffle layout in bot_empires_building_exit.h.
inline int BuildBarracksInteriorShelterCandidates(const BuildingObb& obb, int team, float floorZ,
	BarracksInteriorCandidate outCandidates[kMaxInteriorCandidates],
	float egressMargin = EmpiresBuildingExit::kBarracksEgressMargin)
{
	const float spanX = obb.maxX - obb.minX;
	const float spanY = obb.maxY - obb.minY;
	if (spanX < 160.0f || spanY < 160.0f)
		return 0;
	const float midX = 0.5f * (obb.minX + obb.maxX);
	const float midY = 0.5f * (obb.minY + obb.maxY);
	const float margin = egressMargin > 16.0f ? egressMargin : EmpiresBuildingExit::kBarracksEgressMargin;
	const float insetY = (std::min)(32.0f, spanY * 0.25f);
	const float doorY = (midY + 20.0f <= obb.maxY - insetY) ? (midY + 20.0f) : midY;

	auto toWorld = [&](float lx, float ly) -> Point3D {
		Point3D pt = LocalToWorld(obb, { lx, ly, 0.0f });
		pt.z = floorZ;
		return pt;
	};

	int count = 0;
	auto pushCand = [&](int side, float anchorLx, float anchorLy, float outLx, float outLy,
		const Point3D* wps, int wpCount)
	{
		if (count >= kMaxInteriorCandidates || wpCount <= 0 || wpCount > kMaxInteriorWaypoints)
			return;
		BarracksInteriorCandidate& c = outCandidates[count++];
		c = BarracksInteriorCandidate{};
		c.doorSideIndex = side;
		c.doorAnchor = toWorld(anchorLx, anchorLy);
		LocalDirToWorld(obb, outLx, outLy, c.doorOutwardX, c.doorOutwardY);
		c.interiorWaypointCount = wpCount;
		for (int i = 0; i < wpCount; ++i)
			c.interiorWaypoints[i] = wps[i];
	};

	const bool fullSize = (spanX >= 700.0f && spanY >= 500.0f);

	// Sides 0 (+X) and 1 (-X): primary doorways on both NF and BE barracks.
	for (int dirSign = 1; dirSign >= -1; dirSign -= 2)
	{
		const int side = dirSign > 0 ? 0 : 1;
		const float extX = dirSign > 0 ? (obb.maxX + margin) : (obb.minX - margin);
		const float outLx = static_cast<float>(dirSign);

		if (fullSize)
		{
			// Matches bot_empires_building_exit.h baffle layout: foyer at +/-276, side lanes +168/-156,
			// shielded interior spots tucked behind the baffle wall around +/-145..+/-165.
			const float foyerX = midX + static_cast<float>(dirSign) * 276.0f;
			const float roomX = midX + static_cast<float>(dirSign) * 145.0f;
			const float laneYs[2] = { midY + 168.0f, midY - 156.0f };
			for (float laneY : laneYs)
			{
				if (laneY <= obb.minY + 48.0f || laneY >= obb.maxY - 48.0f)
					continue;
				// 1. Tucked behind doorway baffle in the interior side corridor.
				const Point3D wpsDeep[3] = {
					toWorld(foyerX, doorY),
					toWorld(foyerX, laneY),
					toWorld(roomX, laneY)
				};
				pushCand(side, extX, doorY, outLx, 0.0f, wpsDeep, 3);

				// 2. Quick side-step behind the doorway frame wall (shorter sprint if deeper path blocked).
				const Point3D wpsFrame[2] = {
					toWorld(foyerX, doorY),
					toWorld(foyerX, laneY)
				};
				pushCand(side, extX, doorY, outLx, 0.0f, wpsFrame, 2);
			}
			// 3. Center room behind the entrance baffle (max shielding from doorway line-of-fire).
			const float primaryLaneY = (midY + 168.0f < obb.maxY - 48.0f) ? (midY + 168.0f) : (midY - 156.0f);
			if (primaryLaneY > obb.minY + 48.0f && primaryLaneY < obb.maxY - 48.0f)
			{
				const Point3D wpsCenter[3] = {
					toWorld(foyerX, primaryLaneY),
					toWorld(roomX, primaryLaneY),
					toWorld(roomX, midY)
				};
				pushCand(side, extX, doorY, outLx, 0.0f, wpsCenter, 3);
			}
		}
		else
		{
			const float insideX = dirSign > 0 ? (obb.maxX - (std::min)(96.0f, spanX * 0.30f)) :
				(obb.minX + (std::min)(96.0f, spanX * 0.30f));
			const float sideShift = (std::min)(120.0f, spanY * 0.30f);
			for (float sSign : { 1.0f, -1.0f })
			{
				const float shelterY = ClampFloat(midY + sSign * sideShift, obb.minY + 40.0f, obb.maxY - 40.0f);
				const Point3D wps[2] = {
					toWorld(insideX, midY),
					toWorld(insideX, shelterY)
				};
				pushCand(side, extX, midY, outLx, 0.0f, wps, 2);
			}
		}
	}

	// Sides 2 (+Y) and 3 (-Y): BE barracks side corridors.
	if (team != 2)
	{
		for (int dirSign = 1; dirSign >= -1; dirSign -= 2)
		{
			const int side = dirSign > 0 ? 2 : 3;
			const float extY = dirSign > 0 ? (obb.maxY + margin) : (obb.minY - margin);
			const float foyerY = dirSign > 0 ? (obb.maxY - (std::min)(108.0f, spanY * 0.30f)) :
				(obb.minY + (std::min)(108.0f, spanY * 0.30f));
			const float sideShift = (std::min)(150.0f, spanX * 0.28f);
			const float outLy = static_cast<float>(dirSign);
			for (float sSign : { 1.0f, -1.0f })
			{
				const float shelterX = ClampFloat(midX + sSign * sideShift, obb.minX + 48.0f, obb.maxX - 48.0f);
				const Point3D wps[2] = {
					toWorld(midX, foyerY),
					toWorld(shelterX, foyerY)
				};
				pushCand(side, midX, extY, 0.0f, outLy, wps, 2);
			}
		}
	}

	return count;
}

template <typename DoorAnchorFn, typename HullLegFn, typename InteriorProbeFn>
inline ShelterResolutionResult SelectBestBarracksInteriorShelter(
	const ShelterResolutionRequest& req,
	DoorAnchorFn&& probeDoorAnchorFn,
	HullLegFn&& traceHullLegFn,
	InteriorProbeFn&& probeInteriorSpotFn)
{
	ShelterResolutionResult best;
	if (req.kind != BuildingSurfaceKind::Barracks || !req.buildingFullyBuilt ||
		(req.botTeam != 2 && req.botTeam != 3) || req.buildingTeam != req.botTeam)
		return best;

	const EmpiresBuildingExit::BarracksObb bObb =
		ToBarracksExitObb(req.obb, req.buildingTeam, req.buildingEntIndex);
	// Never sprint inside if the threat is already inside our barracks!
	if (EmpiresBuildingExit::IsPointInsideBarracksObb(
			bObb, req.threatPos.x, req.threatPos.y, req.threatPos.z, 48.0f))
		return best;

	BarracksInteriorCandidate candidates[kMaxInteriorCandidates];
	const int candCount = BuildBarracksInteriorShelterCandidates(
		req.obb, req.buildingTeam, req.buildingBaseZ, candidates);
	if (candCount <= 0)
		return best;

	// Away-from-threat unit vector (2D) to favor leeward doorways when travel distance is similar.
	const float bCenterX = req.obb.originX;
	const float bCenterY = req.obb.originY;
	float awayX = bCenterX - req.threatPos.x;
	float awayY = bCenterY - req.threatPos.y;
	const float awayLen = std::sqrt(awayX * awayX + awayY * awayY);
	if (awayLen > 1.0f)
	{
		awayX /= awayLen;
		awayY /= awayLen;
	}
	else
	{
		awayX = 0.0f;
		awayY = 0.0f;
	}

	float bestScore = (std::numeric_limits<float>::max)();
	for (int ci = 0; ci < candCount; ++ci)
	{
		const BarracksInteriorCandidate& cand = candidates[ci];
		Point3D startPt = req.approachPos;
		Point3D resolvedAnchor = cand.doorAnchor;
		float outerTravel = 0.0f;

		if (!req.botAlreadyInsideBarracks)
		{
			const EmpiresBuildingExit::BarracksEgressAnchorProbe ap =
				probeDoorAnchorFn(cand.doorAnchor.x, cand.doorAnchor.y, req.buildingBaseZ);
			if (ap.groundStartSolid || !ap.groundHit || ap.groundHitSky || ap.inWater)
				continue;
			if (!std::isfinite(ap.groundZ) || !std::isfinite(ap.normalZ) ||
				ap.normalZ < EmpiresBuildingExit::kBarracksEgressMinNormalZ)
				continue;
			const float dz = ap.groundZ - req.buildingBaseZ;
			if (dz < -kMaxStandSpotDrop || dz > kMaxStandSpotRise)
				continue;
			if (!ap.standClear || !ap.hasNavMesh || !ap.navCanReachGoal)
				continue;
			if (EmpiresBuildingExit::IsPointInsideBarracksObb(
					bObb, ap.navAnchor.x, ap.navAnchor.y, ap.navAnchor.z, 0.0f))
				continue;
			resolvedAnchor = { ap.navAnchor.x, ap.navAnchor.y, ap.navAnchor.z };
			startPt = resolvedAnchor;
			outerTravel = Dist2D(req.approachPos, resolvedAnchor);
		}

		// Verify every player-hull leg from doorway anchor (or current inside pos) to the interior shelter spot.
		Point3D prev = startPt;
		float interiorTravel = 0.0f;
		bool legsOk = true;
		for (int wi = 0; wi < cand.interiorWaypointCount; ++wi)
		{
			const Point3D& dst = cand.interiorWaypoints[wi];
			if (!traceHullLegFn(prev.x, prev.y, prev.z, dst.x, dst.y, dst.z))
			{
				legsOk = false;
				break;
			}
			interiorTravel += Dist2D(prev, dst);
			prev = dst;
		}
		if (!legsOk)
			continue;

		const Point3D& finalSpotRaw = cand.interiorWaypoints[cand.interiorWaypointCount - 1];
		const InteriorSpotProbe sp = probeInteriorSpotFn(finalSpotRaw);
		if (!sp.groundValid || !sp.hullClear || !sp.shieldedFromThreat || !sp.hasSolidInteriorAim)
			continue;

		Point3D finalSpot = finalSpotRaw;
		finalSpot.z = sp.floorZ;

		// Respect teammate spacing inside the barracks too.
		bool crowded = false;
		if (req.teammateSpots != nullptr)
		{
			for (std::size_t ti = 0; ti < req.teammateCount; ++ti)
			{
				if (Dist2D(finalSpot, req.teammateSpots[ti]) < kTightTeammateSpacing)
				{
					crowded = true;
					break;
				}
			}
		}
		if (crowded)
			continue;

		// Favor doorways facing away from the shooter when travel distance is close.
		const float doorAwayDot = cand.doorOutwardX * awayX + cand.doorOutwardY * awayY;
		const float leewardBonus = doorAwayDot * 180.0f;
		const float totalTravel = outerTravel + interiorTravel;
		const float score = totalTravel - leewardBonus;

		if (score < bestScore)
		{
			bestScore = score;
			best.found = true;
			best.kind = CoverShelterKind::BarracksInterior;
			best.doorSideIndex = cand.doorSideIndex;
			best.doorAnchor = resolvedAnchor;
			best.interiorWaypointCount = cand.interiorWaypointCount;
			for (int wi = 0; wi < cand.interiorWaypointCount; ++wi)
			{
				best.interiorWaypoints[wi] = cand.interiorWaypoints[wi];
				best.interiorWaypoints[wi].z = sp.floorZ;
			}
			best.shelterSpot = finalSpot;
			best.shelterAim = sp.interiorAimPos;
			best.travelDist2D = totalTravel;
			best.shieldedFromThreat = true;
		}
	}

	return best;
}

template <typename LeewardProbeFn>
inline ShelterResolutionResult SelectBestLeewardSurfaceSpot(
	const ShelterResolutionRequest& req, LeewardProbeFn&& probeLeewardFn)
{
	ShelterResolutionResult best;
	std::vector<SurfaceCandidate> candidates;
	GeneratePerimeterCandidates(req.obb, req.approachPos, candidates);

	const float toThreatXRaw = req.threatPos.x - req.obb.originX;
	const float toThreatYRaw = req.threatPos.y - req.obb.originY;
	const float threatLen = std::sqrt(toThreatXRaw * toThreatXRaw + toThreatYRaw * toThreatYRaw);
	const float toThreatX = threatLen > 1.0f ? (toThreatXRaw / threatLen) : 1.0f;
	const float toThreatY = threatLen > 1.0f ? (toThreatYRaw / threatLen) : 0.0f;

	struct EvalLeeward
	{
		SurfaceCandidate cand{};
		LeewardProbeResult probe{};
		float exposureDot = 0.0f;
		float minTeammateDist = 1.0e9f;
		bool hitsBadSpot = false;
	};
	std::vector<EvalLeeward> evaluated;
	evaluated.reserve(candidates.size());

	for (const SurfaceCandidate& cand : candidates)
	{
		const Point3D approxStand = {
			cand.wallWorld.x + cand.normalWorldX * 32.0f,
			cand.wallWorld.y + cand.normalWorldY * 32.0f,
			req.buildingBaseZ
		};
		// Strict VF/Pad vehicle-lane exclusion: NEVER stand in VF spawn bay or exit ramp!
		if (IsInVehicleLaneExclusion(req.kind, req.obb, approxStand, req.vehicleActiveInLane))
			continue;

		EvalLeeward ev;
		ev.cand = cand;
		ev.probe = probeLeewardFn(cand);
		if (!ev.probe.stand.valid || !ev.probe.stand.hitsBuilding)
			continue;
		if (IsInVehicleLaneExclusion(req.kind, req.obb, ev.probe.stand.standPos, req.vehicleActiveInLane))
			continue;
		if (req.kind != BuildingSurfaceKind::MapObject &&
			IsInsideBuildingFootprint(req.obb, ev.probe.stand.standPos, 16.0f))
			continue;
		if (!IsStandElevationValidForSpan(req.kind, req.buildingBaseZ, req.obb.originZ + req.obb.maxZ,
				ev.probe.stand.standPos.z, ev.probe.stand.groundNormalZ, ev.probe.stand.inWater))
			continue;

		ev.exposureDot = cand.normalWorldX * toThreatX + cand.normalWorldY * toThreatY;
		if (req.teammateSpots != nullptr)
		{
			for (std::size_t i = 0; i < req.teammateCount; ++i)
			{
				const float d = Dist2D(ev.probe.stand.standPos, req.teammateSpots[i]);
				if (d < ev.minTeammateDist)
					ev.minTeammateDist = d;
			}
		}
		if (req.badSpots != nullptr)
		{
			for (std::size_t i = 0; i < req.badSpotCount; ++i)
			{
				if (Dist2D(ev.probe.stand.standPos, req.badSpots[i]) < 150.0f)
				{
					ev.hitsBadSpot = true;
					break;
				}
			}
		}
		evaluated.push_back(ev);
	}

	// Pass 0: verified trace-shielded on threat-opposite leeward face (exposureDot <= 0.15), >= 96 HU spacing.
	// Pass 1: verified trace-shielded anywhere on perimeter, >= 86 HU spacing.
	// Pass 2: geometric leeward backside (exposureDot <= -0.25), >= 86 HU spacing (fallback if trace unshielded).
	for (int pass = 0; pass < 3; ++pass)
	{
		float bestScore = (std::numeric_limits<float>::max)();
		const EvalLeeward* bestEv = nullptr;
		const float minSpacing = (pass == 0) ? kMinTeammateSpacing : kTightTeammateSpacing;

		for (std::size_t idx = 0; idx < evaluated.size(); ++idx)
		{
			const EvalLeeward& ev = evaluated[idx];
			if (ev.hitsBadSpot)
				continue;
			const bool sectorBanned = ev.cand.sector >= 0 && ev.cand.sector < kPerimeterSectorCount &&
				((req.bannedSectorMask & (1u << static_cast<unsigned>(ev.cand.sector))) != 0u);
			if (sectorBanned)
				continue;
			if (ev.minTeammateDist < minSpacing)
				continue;
			if (pass == 0 && (!ev.probe.shieldedFromThreat || ev.exposureDot > 0.15f))
				continue;
			if (pass == 1 && !ev.probe.shieldedFromThreat)
				continue;
			if (pass == 2 && ev.exposureDot > -0.25f)
				continue;

			const float travel = Dist2D(req.approachPos, ev.probe.stand.standPos);
			const float dz = std::fabs(ev.probe.stand.standPos.z - req.buildingBaseZ);
			// Strongly prefer the directly opposite backside (exposureDot == -1) while keeping travel short.
			float score = travel + (ev.exposureDot + 1.0f) * 260.0f;
			if (dz > 20.0f)
				score += (dz - 20.0f) * 1.5f;
			if (ev.minTeammateDist < 128.0f)
				score += (128.0f - ev.minTeammateDist) * 0.25f;
			score += ((static_cast<int>(idx) + req.tieBreakParity) & 1) ? 0.5f : 0.0f;

			if (score < bestScore)
			{
				bestScore = score;
				bestEv = &ev;
			}
		}
		if (bestEv != nullptr)
		{
			best.found = true;
			best.kind = CoverShelterKind::LeewardExterior;
			best.shelterSpot = bestEv->probe.stand.standPos;
			best.shelterAim = bestEv->probe.stand.aimPos;
			best.leewardFace = bestEv->cand.face;
			best.leewardSector = bestEv->cand.sector;
			best.travelDist2D = Dist2D(req.approachPos, bestEv->probe.stand.standPos);
			best.shieldedFromThreat = bestEv->probe.shieldedFromThreat;
			return best;
		}
	}

	return best;
}

// Unified two-tier building shelter resolver:
//   Tier A: Walkable interior shelter for a built friendly Barracks with at least one passable door.
//   Tier B: Leeward exterior backside for VF (strictly outside vehicle bay/lane), solid buildings
//           (Refinery, Radar, Armory, Turrets), or Barracks whose doors are all blocked.
template <typename DoorAnchorFn, typename HullLegFn, typename InteriorProbeFn, typename LeewardProbeFn>
inline ShelterResolutionResult ResolveBuildingCoverShelter(
	const ShelterResolutionRequest& req,
	DoorAnchorFn&& probeDoorAnchorFn,
	HullLegFn&& traceHullLegFn,
	InteriorProbeFn&& probeInteriorSpotFn,
	LeewardProbeFn&& probeLeewardFn)
{
	if (req.kind == BuildingSurfaceKind::Barracks && req.buildingFullyBuilt &&
		req.botTeam == req.buildingTeam && (req.botTeam == 2 || req.botTeam == 3))
	{
		const ShelterResolutionResult interior = SelectBestBarracksInteriorShelter(
			req, probeDoorAnchorFn, traceHullLegFn, probeInteriorSpotFn);
		if (interior.found)
			return interior;
	}
	return SelectBestLeewardSurfaceSpot(req, probeLeewardFn);
}
// Playtest 10.12.: Opportunistic build-assist when a free engineer is near an unfinished
// friendly building (including human-placed structures). Hands off to requestEmpiresBuildAssignment
// so the engineer routes cleanly onto an open stand spot and helps weld until m_bFullyBuilt.
constexpr float kNearbyUnbuiltAssistRadius = 1000.0f;
constexpr float kNearbyUnbuiltAssistMaxDz = 260.0f;
constexpr int kNearbyUnbuiltMaxBuildersMajor = 3;
constexpr int kNearbyUnbuiltMaxBuildersMinor = 2;

inline bool ShouldAssistNearbyUnbuiltBuilding(
	bool isEngineer, bool busyOrHigherDuty, bool inCombatOrEnemySeen,
	bool fullyBuilt, int health, int maxHealth,
	float dist2D, float absDz, int currentBuilders, bool isMinorStructure)
{
	if (!isEngineer || busyOrHigherDuty || inCombatOrEnemySeen)
		return false;
	if (fullyBuilt || health <= 0 || maxHealth <= 0 || health >= maxHealth)
		return false;
	if (dist2D > kNearbyUnbuiltAssistRadius || absDz > kNearbyUnbuiltAssistMaxDz)
		return false;
	const int cap = isMinorStructure ? kNearbyUnbuiltMaxBuildersMinor : kNearbyUnbuiltMaxBuildersMajor;
	return currentBuilders < cap;
}

} // namespace EmpiresEngineerSurface

#endif
