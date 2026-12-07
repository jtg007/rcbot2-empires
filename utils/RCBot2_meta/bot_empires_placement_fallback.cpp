#include "bot_empires_placement_fallback.h"

#include "bot.h"
#include "bot_empires.h"
#include "bot_empires_world_snapshot.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#include "bot_mods.h"
#include "engine/IEngineTrace.h"
#include "iserverunknown.h"
#include "navmesh/util/UtilTrace.h"

#include <algorithm>
#include <cmath>
#include <cstring>

extern IVEngineServer* engine;
extern IServerGameEnts* servergameents;
extern IEngineTrace* enginetrace;
extern CGlobalVars* gpGlobals;

namespace EmpiresPlacementFallback
{
namespace
{
constexpr unsigned int kFallbackHullMask = MASK_SHOT | CONTENTS_GRATE | CONTENTS_WATER; // 0x4600402b

bool IsIgnoredDebrisClass(const char* cls)
{
	if (cls == nullptr)
		return false;
	return std::strcmp(cls, "emp_eng_crate") == 0 ||
		std::strcmp(cls, "prop_physics_multiplayer") == 0;
}

class CPlacementFallbackHullFilter : public CTraceFilter
{
public:
	bool ShouldHitEntity(IHandleEntity* handle, int /*contentsMask*/) override
	{
		if (handle == nullptr)
			return true;
		IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
		IServerNetworkable* networkable = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* edict = networkable != nullptr ? networkable->GetEdict() : nullptr;
		if (edict == nullptr || edict->IsFree())
			return false;
		const int idx = engine != nullptr ? engine->IndexOfEdict(edict) : 0;
		if (idx == 0)
			return true; // worldspawn
		const char* cls = edict->GetClassName();
		if (IsIgnoredDebrisClass(cls))
			return false;
		if (gpGlobals != nullptr && idx > 0 && idx <= gpGlobals->maxClients)
		{
			if (!CBotGlobals::entityIsAlive(edict))
				return false;
		}
		const ICollideable* col = edict->GetCollideable();
		if (col != nullptr && (col->GetSolid() == SOLID_NONE ||
			(col->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) != 0))
			return false;
		return true;
	}
};

EmpiresNativePlacement::Result EvaluateGeometricFallbackLive(
	const EmpiresNativePlacement::ContextIdentity& context, const Vector& origin,
	int buildingType, EmpiresNativePlacement::Diagnostics* diagnostics,
	bool skipRange, RejectReason& outRejectReason)
{
	outRejectReason = RejectReason::None;
	if (CBotGlobals::getCurrentMod() == nullptr ||
		CBotGlobals::getCurrentMod()->getBotType() != BOTTYPE_EMPIRES)
	{
		outRejectReason = RejectReason::RuntimeUnavailable;
		return EmpiresNativePlacement::Unavailable(diagnostics, EmpiresNativePlacement::UnavailableReason::WrongMod);
	}
	if (!EmpiresIsMatchLive())
	{
		outRejectReason = RejectReason::NotMatchLive;
		return EmpiresNativePlacement::Result::Invalid;
	}
	if (engine == nullptr || gpGlobals == nullptr || enginetrace == nullptr || servergameents == nullptr)
	{
		outRejectReason = RejectReason::RuntimeUnavailable;
		return EmpiresNativePlacement::Unavailable(diagnostics, EmpiresNativePlacement::UnavailableReason::RuntimeUnavailable);
	}
	if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z))
	{
		outRejectReason = RejectReason::InvalidOrigin;
		return EmpiresNativePlacement::Unavailable(diagnostics, EmpiresNativePlacement::UnavailableReason::OriginInvalid);
	}

	EmpiresNativePlacement::ContextIdentity current;
	if (!EmpiresNativePlacement::CaptureContext(context.index, current))
	{
		outRejectReason = RejectReason::RuntimeUnavailable;
		return EmpiresNativePlacement::Unavailable(diagnostics, EmpiresNativePlacement::UnavailableReason::PlayerUnresolved);
	}
	if (!context.matches(current))
	{
		outRejectReason = RejectReason::RuntimeUnavailable;
		return EmpiresNativePlacement::Unavailable(diagnostics, EmpiresNativePlacement::UnavailableReason::StalePlayer);
	}
	edict_t* playerEdict = engine->PEntityOfEntIndex(context.index);
	if (playerEdict == nullptr || playerEdict->IsFree())
	{
		outRejectReason = RejectReason::RuntimeUnavailable;
		return EmpiresNativePlacement::Unavailable(diagnostics, EmpiresNativePlacement::UnavailableReason::PlayerUnresolved);
	}
	const int team = CClassInterface::getTeam(playerEdict);
	if (team != 2 && team != 3)
	{
		outRejectReason = RejectReason::RuntimeUnavailable;
		return EmpiresNativePlacement::Unavailable(diagnostics, EmpiresNativePlacement::UnavailableReason::TeamInvalid);
	}
	if (diagnostics != nullptr)
	{
		diagnostics->team = team;
		diagnostics->contextOriginSource = "geometric-fallback";
	}

	const BuildingCollisionSpec spec = SpecForBuilding(buildingType, team);
	if (!spec.valid)
	{
		outRejectReason = RejectReason::UnsupportedBuildingType;
		return EmpiresNativePlacement::Result::Invalid;
	}

	GeometricProbeInput probe;
	probe.matchLive = true;
	probe.originFinite = true;
	probe.skipRange = skipRange;
	probe.originZ = origin.z;

	const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
	for (const EmpiresSnapshotVehicle& v : snap.vehicles)
	{
		if (v.isCV && v.team == team && v.alive)
		{
			const float d = (origin - v.origin).Length();
			if (!probe.hasOwnCv || d < probe.cvDistance)
			{
				probe.hasOwnCv = true;
				probe.cvDistance = d;
			}
		}
	}
	for (const EmpiresSnapshotPlayer& p : snap.players)
	{
		if (!p.alive || p.observer)
			continue;
		const float d = (origin - p.origin).Length();
		if (p.team == team && p.clientIndex != context.index)
		{
			if (d < probe.nearestFriendlyDist)
				probe.nearestFriendlyDist = d;
		}
		else if ((p.team == 2 || p.team == 3) && p.team != team)
		{
			if (d < probe.nearestEnemyDist)
				probe.nearestEnemyDist = d;
		}
	}
	for (const EmpiresSnapshotBuilding& b : snap.buildings)
	{
		if ((b.team == 2 || b.team == 3) && b.team != team)
		{
			const float d = (origin - b.origin).Length();
			if (d < probe.nearestEnemyDist)
				probe.nearestEnemyDist = d;
		}
	}

	// Fast reject before traces: out of CV/teammate range or enemy too close.
	if (!EvaluateRangeAndEnemies(probe.skipRange, probe.hasOwnCv, probe.cvDistance,
		probe.nearestFriendlyDist, probe.nearestEnemyDist, &outRejectReason))
		return EmpiresNativePlacement::Result::Invalid;

	// Center ground probe: verifies solid non-sky, non-water ground and acceptable local slope.
	CTraceFilterWorldOnly worldFilter;
	{
		Ray_t ray;
		trace_t hit;
		ray.Init(Vector(origin.x, origin.y, origin.z + 64.0f), Vector(origin.x, origin.y, origin.z - 96.0f));
		enginetrace->TraceRay(ray, MASK_SOLID_BRUSHONLY, &worldFilter, &hit);
		probe.centerStartSolid = hit.startsolid || hit.allsolid;
		probe.centerGroundHit = !probe.centerStartSolid && hit.fraction < 1.0f;
		probe.centerHitSky = hit.DidHit() && ((hit.surface.flags & SURF_SKY) != 0);
		probe.centerGroundZ = hit.endpos.z;
		probe.centerNormalZ = hit.plane.normal.z;
		const float checkZ = probe.centerGroundHit ? probe.centerGroundZ : origin.z;
		probe.centerInWater =
			((enginetrace->GetPointContents(Vector(origin.x, origin.y, checkZ + 4.0f)) & MASK_WATER) != 0) ||
			((enginetrace->GetPointContents(Vector(origin.x, origin.y, checkZ + 24.0f)) & MASK_WATER) != 0);
	}
	if (probe.centerStartSolid || !probe.centerGroundHit || probe.centerHitSky || probe.centerInWater ||
		std::fabs(probe.centerGroundZ - probe.originZ) > kMaxOriginGroundDelta ||
		probe.centerNormalZ < spec.maxSlopeNormalZ)
		return EvaluateGeometry(spec, probe, &outRejectReason);

	const float groundZ = probe.centerGroundZ;
	const float hullBottomZ = HullBottomOffsetZ(spec);
	const Box3D candidateBox{
		origin.x + spec.offsetX - spec.radius,
		origin.y + spec.offsetY - spec.radius,
		groundZ + hullBottomZ,
		origin.x + spec.offsetX + spec.radius,
		origin.y + spec.offsetY + spec.radius,
		groundZ + hullBottomZ + spec.height
	};

	// Explicit AABB overlap guard against buildings, walls, vehicles, and living on-foot players.
	auto overlapsEntityBox = [&candidateBox](const Vector& mins, const Vector& maxs) -> bool
	{
		if (maxs.x <= mins.x || maxs.y <= mins.y || maxs.z <= mins.z)
			return false;
		const Box3D other{mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z};
		return BoxesOverlap3D(candidateBox, other);
	};
	for (const EmpiresSnapshotBuilding& b : snap.buildings)
	{
		if (b.edict == nullptr || b.edict->IsFree() || IsIgnoredDebrisClass(b.className))
			continue;
		if (overlapsEntityBox(b.worldMins, b.worldMaxs))
		{
			probe.overlapsBlockingEntity = true;
			outRejectReason = RejectReason::EntityOverlap;
			return EmpiresNativePlacement::Result::Invalid;
		}
	}
	for (const EmpiresSnapshotWall& w : snap.walls)
	{
		if (w.edict == nullptr || w.edict->IsFree())
			continue;
		if (overlapsEntityBox(w.worldMins, w.worldMaxs))
		{
			probe.overlapsBlockingEntity = true;
			outRejectReason = RejectReason::EntityOverlap;
			return EmpiresNativePlacement::Result::Invalid;
		}
	}
	for (const EmpiresSnapshotVehicle& v : snap.vehicles)
	{
		if (v.edict == nullptr || v.edict->IsFree())
			continue;
		if (overlapsEntityBox(v.worldMins, v.worldMaxs))
		{
			probe.overlapsBlockingEntity = true;
			outRejectReason = RejectReason::EntityOverlap;
			return EmpiresNativePlacement::Result::Invalid;
		}
	}
	for (const EmpiresSnapshotPlayer& p : snap.players)
	{
		if (!p.alive || p.observer || p.inVehicle || p.edict == nullptr || p.edict->IsFree())
			continue;
		const ICollideable* col = p.edict->GetCollideable();
		if (col != nullptr && (col->GetSolid() == SOLID_NONE ||
			(col->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) != 0))
			continue;
		const Box3D playerBox{
			p.origin.x - 16.0f, p.origin.y - 16.0f, p.origin.z,
			p.origin.x + 16.0f, p.origin.y + 16.0f, p.origin.z + 72.0f
		};
		if (BoxesOverlap3D(candidateBox, playerBox))
		{
			probe.overlapsBlockingEntity = true;
			outRejectReason = RejectReason::EntityOverlap;
			return EmpiresNativePlacement::Result::Invalid;
		}
	}

	// 8-point perimeter ring matching EmpBuildingPlacementRules::ForCircle(8, R).
	const float ringTopZ = groundZ + (std::max)(spec.maxRingRise + 32.0f, 64.0f);
	const float ringBotZ = groundZ - spec.maxRingDrop - 24.0f;
	for (int i = 0; i < kRingSampleCount; ++i)
	{
		float dx = 0.0f, dy = 0.0f;
		RingSampleOffset(i, spec.radius, dx, dy);
		const float rx = origin.x + spec.offsetX + dx;
		const float ry = origin.y + spec.offsetY + dy;
		Ray_t ray;
		trace_t hit;
		ray.Init(Vector(rx, ry, ringTopZ), Vector(rx, ry, ringBotZ));
		enginetrace->TraceRay(ray, MASK_SOLID_BRUSHONLY, &worldFilter, &hit);
		RingProbe& rp = probe.ring[i];
		rp.startSolid = hit.startsolid || hit.allsolid;
		rp.hit = !rp.startSolid && hit.fraction < 1.0f;
		rp.hitSky = hit.DidHit() && ((hit.surface.flags & SURF_SKY) != 0);
		rp.groundZ = hit.endpos.z;
		rp.normalZ = hit.plane.normal.z;
		const float sampleZ = rp.hit ? rp.groundZ : groundZ;
		rp.inWater =
			((enginetrace->GetPointContents(Vector(rx, ry, sampleZ + 6.0f)) & MASK_WATER) != 0) ||
			((enginetrace->GetPointContents(Vector(rx, ry, groundZ + 6.0f)) & MASK_WATER) != 0);
		if (rp.hitSky || rp.inWater || rp.startSolid || !rp.hit ||
			rp.normalZ < spec.maxSlopeNormalZ ||
			(groundZ - rp.groundZ) > spec.maxRingDrop ||
			(rp.groundZ - groundZ) > spec.maxRingRise)
			return EvaluateGeometry(spec, probe, &outRejectReason);
	}

	// 3D building hull clearance trace against world geometry, props, buildings, units, and water.
	{
		const Vector hullAnchor(origin.x, origin.y, groundZ);
		const Vector hullMins(spec.offsetX - spec.radius, spec.offsetY - spec.radius, hullBottomZ);
		const Vector hullMaxs(spec.offsetX + spec.radius, spec.offsetY + spec.radius, hullBottomZ + spec.height);
		Ray_t ray;
		trace_t hit;
		ray.Init(hullAnchor, hullAnchor, hullMins, hullMaxs);
		CPlacementFallbackHullFilter hullFilter;
		enginetrace->TraceRay(ray, kFallbackHullMask, &hullFilter, &hit);
		probe.hullClear = !hit.startsolid && !hit.allsolid && hit.fraction >= 1.0f;
		probe.hullHitSkyOrNodraw = hit.DidHit() && ((hit.surface.flags & (SURF_SKY | SURF_NODRAW)) != 0);
		probe.hullInWater = (hit.contents & MASK_WATER) != 0;
	}

	return EvaluateGeometry(spec, probe, &outRejectReason);
}
} // namespace

Resolution CanPlaceWithFallback(const EmpiresNativePlacement::ContextIdentity& context,
	const Vector& origin, int buildingType, EmpiresNativePlacement::Diagnostics* diagnostics,
	bool skipRange)
{
	EmpiresNativePlacement::Diagnostics localDiag;
	const EmpiresNativePlacement::Result nativeResult =
		EmpiresNativePlacement::CanPlaceNative(context, origin, buildingType, &localDiag, skipRange);
	if (diagnostics != nullptr)
		*diagnostics = localDiag;
	return ResolveWithFallback(nativeResult, localDiag.reason,
		[&](RejectReason& rejectReason) {
			return EvaluateGeometricFallbackLive(context, origin, buildingType, diagnostics, skipRange, rejectReason);
		});
}
} // namespace EmpiresPlacementFallback
