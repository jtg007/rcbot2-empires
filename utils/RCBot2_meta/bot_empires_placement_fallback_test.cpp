// Offline unit tests for EmpiresPlacementFallback, EmpiresNativePlacement three-state arbitration,
// geometric terrain/slope/water/hull/entity boundaries, and server-rejection spot backoff.
#include "bot_empires_placement_fallback.h"
#include "bot_empires_spatial.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>

using namespace EmpiresPlacementFallback;
using NativeResult = EmpiresNativePlacement::Result;
using UnavailableReason = EmpiresNativePlacement::UnavailableReason;

namespace
{
void Require(bool condition, const char* message)
{
	if (!condition)
	{
		std::cerr << "FAIL: " << message << "\n";
		std::exit(1);
	}
}

GeometricProbeInput MakeFlatClearProbe(float groundZ = 100.0f)
{
	GeometricProbeInput in;
	in.matchLive = true;
	in.originFinite = true;
	in.skipRange = false;
	in.hasOwnCv = true;
	in.cvDistance = 1200.0f;
	in.nearestFriendlyDist = 800.0f;
	in.nearestEnemyDist = 5000.0f;
	in.originZ = groundZ;
	in.centerGroundHit = true;
	in.centerStartSolid = false;
	in.centerHitSky = false;
	in.centerInWater = false;
	in.centerGroundZ = groundZ;
	in.centerNormalZ = 1.0f;
	in.hullClear = true;
	in.hullHitSkyOrNodraw = false;
	in.hullInWater = false;
	in.overlapsBlockingEntity = false;
	for (int i = 0; i < kRingSampleCount; ++i)
	{
		in.ring[i].hit = true;
		in.ring[i].startSolid = false;
		in.ring[i].hitSky = false;
		in.ring[i].inWater = false;
		in.ring[i].groundZ = groundZ;
		in.ring[i].normalZ = 1.0f;
	}
	return in;
}
} // namespace

int main()
{
	// 1. Strict three-state switch: Allowed (Valid), Blocked (Invalid), Unavailable.
	{
		int fallbackCalls = 0;
		const auto validRes = ResolveWithFallback(NativeResult::Valid, UnavailableReason::None,
			[&](RejectReason& r) {
				++fallbackCalls;
				r = RejectReason::HullObstructed;
				return NativeResult::Invalid;
			});
		Require(validRes.result == NativeResult::Valid && !validRes.usedFallback && fallbackCalls == 0,
			"TRI-1 native Valid bypasses fallback completely");

		const auto blockedRes = ResolveWithFallback(NativeResult::Invalid, UnavailableReason::None,
			[&](RejectReason& r) {
				++fallbackCalls;
				r = RejectReason::None;
				return NativeResult::Valid;
			});
		Require(blockedRes.result == NativeResult::Invalid && !blockedRes.usedFallback && fallbackCalls == 0,
			"TRI-2 native Invalid/Blocked is NEVER overridden and never invokes fallback");

		const auto winAllowed = ResolveWithFallback(NativeResult::Unavailable, UnavailableReason::UnsupportedPlatform,
			[&](RejectReason& r) {
				++fallbackCalls;
				r = RejectReason::None;
				return NativeResult::Valid;
			});
		Require(winAllowed.result == NativeResult::Valid && winAllowed.usedFallback &&
			winAllowed.rejectReason == RejectReason::None && fallbackCalls == 1,
			"TRI-3 Unavailable (UnsupportedPlatform / Windows) invokes fallback and returns Valid");

		const auto patchedBlocked = ResolveWithFallback(NativeResult::Unavailable, UnavailableReason::BinaryIdentityUnavailable,
			[&](RejectReason& r) {
				++fallbackCalls;
				r = RejectReason::SlopeTooSteep;
				return NativeResult::Invalid;
			});
		Require(patchedBlocked.result == NativeResult::Invalid && patchedBlocked.usedFallback &&
			patchedBlocked.rejectReason == RejectReason::SlopeTooSteep && fallbackCalls == 2,
			"TRI-4 Unavailable (BinaryIdentityUnavailable / patched Linux) invokes fallback and propagates Invalid");

		const auto forcedRes = ResolveWithFallback(NativeResult::Unavailable, UnavailableReason::FallbackForced,
			[&](RejectReason& r) {
				++fallbackCalls;
				r = RejectReason::None;
				return NativeResult::Valid;
			});
		Require(forcedRes.result == NativeResult::Valid && forcedRes.usedFallback && fallbackCalls == 3,
			"TRI-5 Unavailable (FallbackForced diagnostic cvar) invokes fallback");

		// Hard context/runtime errors must NOT trigger geometric fallback.
		const UnavailableReason nonFallbackReasons[] = {
			UnavailableReason::WrongMod,
			UnavailableReason::RuntimeUnavailable,
			UnavailableReason::TraceVisualizationEnabled,
			UnavailableReason::InvalidContext,
			UnavailableReason::StalePlayer,
			UnavailableReason::TeamInvalid,
			UnavailableReason::ContextOriginDirty,
			UnavailableReason::StaleTeamContext,
			UnavailableReason::OriginInvalid,
		};
		const int beforeHard = fallbackCalls;
		for (UnavailableReason reason : nonFallbackReasons)
		{
			const auto res = ResolveWithFallback(NativeResult::Unavailable, reason,
				[&](RejectReason& r) {
					++fallbackCalls;
					r = RejectReason::None;
					return NativeResult::Valid;
				});
			Require(res.result == NativeResult::Unavailable && !res.usedFallback,
				"TRI-6 context/runtime Unavailable does not bypass safety checks via geometry");
		}
		Require(fallbackCalls == beforeHard, "TRI-6b fallback callback was never called for context errors");
	}

	// 2. Building collision specifications (Empires scripts/buildings.txt parity).
	{
		const BuildingCollisionSpec nfRax = SpecForBuilding(1, 2);
		const BuildingCollisionSpec beRax = SpecForBuilding(1, 3);
		const BuildingCollisionSpec nfVf = SpecForBuilding(5, 2);
		const BuildingCollisionSpec beVf = SpecForBuilding(5, 3);
		const BuildingCollisionSpec padBe = SpecForBuilding(4, 3);
		const BuildingCollisionSpec turret = SpecForBuilding(8, 2);
		const BuildingCollisionSpec unknown = SpecForBuilding(6, 2);

		Require(nfRax.valid && nfRax.radius == 350.0f && nfRax.height == 210.0f && HullBottomOffsetZ(nfRax) == 10.0f,
			"SPEC-1 NF Barracks dimensions");
		Require(beRax.valid && beRax.radius == 375.0f && beRax.height == 185.0f,
			"SPEC-2 BE Barracks dimensions");
		Require(nfVf.valid && nfVf.radius == 600.0f && nfVf.height == 500.0f &&
			beVf.valid && beVf.radius == 600.0f && beVf.height == 300.0f,
			"SPEC-3 Vehicle Factory NF/BE dimensions");
		Require(padBe.valid && padBe.radius == 450.0f && padBe.offsetX == 25.0f,
			"SPEC-4 BE Repair Pad dimensions and X offset");
		Require(turret.valid && turret.radius == 60.0f && turret.height == 60.0f &&
			HullBottomOffsetZ(turret) == kMinHullBottomZ,
			"SPEC-5 Turret dimensions and floor clearance");
		Require(!unknown.valid, "SPEC-6 unsupported building type 6 marked invalid");
	}

	// 3. Geometric evaluation boundaries (valid spot, slope, water, void, uneven terrain, hull, overlap, range/enemies).
	{
		const BuildingCollisionSpec rax = SpecForBuilding(1, 2); // R=350, maxSlopeNormalZ=0.92, drop<=46, rise<=32
		RejectReason reason = RejectReason::RuntimeUnavailable;

		// Valid flat clear site
		GeometricProbeInput flat = MakeFlatClearProbe(120.0f);
		Require(EvaluateGeometry(rax, flat, &reason) == NativeResult::Valid && reason == RejectReason::None,
			"GEO-1 flat, dry, clear, in-range spot is Valid");

		// Slight acceptable slope and minor terrain variation within limits
		GeometricProbeInput gentle = MakeFlatClearProbe(120.0f);
		gentle.centerNormalZ = 0.93f;
		gentle.ring[0].groundZ = 100.0f; // drop 20 <= 46
		gentle.ring[0].normalZ = 0.93f;
		gentle.ring[4].groundZ = 140.0f; // rise 20 <= 32
		gentle.ring[4].normalZ = 0.93f;
		Require(EvaluateGeometry(rax, gentle, &reason) == NativeResult::Valid && reason == RejectReason::None,
			"GEO-2 gentle terrain inside slope and drop/rise tolerances is Valid");

		// Steep center slope rejected
		GeometricProbeInput steepCenter = MakeFlatClearProbe(120.0f);
		steepCenter.centerNormalZ = 0.85f; // < 0.92
		Require(EvaluateGeometry(rax, steepCenter, &reason) == NativeResult::Invalid && reason == RejectReason::SlopeTooSteep,
			"GEO-3 steep center slope rejected");

		// Steep perimeter ring slope rejected
		GeometricProbeInput steepRing = MakeFlatClearProbe(120.0f);
		steepRing.ring[3].normalZ = 0.88f; // < 0.92
		Require(EvaluateGeometry(rax, steepRing, &reason) == NativeResult::Invalid && reason == RejectReason::SlopeTooSteep,
			"GEO-4 steep perimeter slope rejected");

		// Cliff drop on perimeter ring rejected (matches ForUnevenCylinderTraces -50 HU)
		GeometricProbeInput cliffDrop = MakeFlatClearProbe(120.0f);
		cliffDrop.ring[5].groundZ = 70.0f; // drop 50 > 46
		Require(EvaluateGeometry(rax, cliffDrop, &reason) == NativeResult::Invalid && reason == RejectReason::UnevenTerrain,
			"GEO-5 cliff drop on perimeter ring rejected");

		// Steep uphill step on perimeter ring rejected
		GeometricProbeInput ridgeRise = MakeFlatClearProbe(120.0f);
		ridgeRise.ring[2].groundZ = 160.0f; // rise 40 > 32
		Require(EvaluateGeometry(rax, ridgeRise, &reason) == NativeResult::Invalid && reason == RejectReason::UnevenTerrain,
			"GEO-6 uphill ridge on perimeter ring rejected");

		// Missing ring ground (void/pit edge) rejected
		GeometricProbeInput ringVoid = MakeFlatClearProbe(120.0f);
		ringVoid.ring[6].hit = false;
		Require(EvaluateGeometry(rax, ringVoid, &reason) == NativeResult::Invalid && reason == RejectReason::UnevenTerrain,
			"GEO-7 missing ground on ring edge rejected");

		// Water checks: center, ring, and hull
		GeometricProbeInput centerWater = MakeFlatClearProbe(120.0f);
		centerWater.centerInWater = true;
		Require(EvaluateGeometry(rax, centerWater, &reason) == NativeResult::Invalid && reason == RejectReason::InWater,
			"GEO-8 water at center rejected");

		GeometricProbeInput ringWater = MakeFlatClearProbe(120.0f);
		ringWater.ring[1].inWater = true;
		Require(EvaluateGeometry(rax, ringWater, &reason) == NativeResult::Invalid && reason == RejectReason::InWater,
			"GEO-9 water on perimeter ring rejected");

		GeometricProbeInput hullWater = MakeFlatClearProbe(120.0f);
		hullWater.hullInWater = true;
		Require(EvaluateGeometry(rax, hullWater, &reason) == NativeResult::Invalid && reason == RejectReason::InWater,
			"GEO-10 water inside building hull rejected");

		// Void / no ground / sky / startsolid at center
		GeometricProbeInput noGround = MakeFlatClearProbe(120.0f);
		noGround.centerGroundHit = false;
		Require(EvaluateGeometry(rax, noGround, &reason) == NativeResult::Invalid && reason == RejectReason::NoGroundOrVoid,
			"GEO-11 missing ground (void) at center rejected");

		GeometricProbeInput centerSolid = MakeFlatClearProbe(120.0f);
		centerSolid.centerStartSolid = true;
		Require(EvaluateGeometry(rax, centerSolid, &reason) == NativeResult::Invalid && reason == RejectReason::NoGroundOrVoid,
			"GEO-12 center startsolid inside geometry rejected");

		GeometricProbeInput floating = MakeFlatClearProbe(120.0f);
		floating.originZ = 210.0f; // 90 HU above ground > 64 HU
		Require(EvaluateGeometry(rax, floating, &reason) == NativeResult::Invalid && reason == RejectReason::NoGroundOrVoid,
			"GEO-13 candidate floating far above ground rejected");

		GeometricProbeInput skyFloor = MakeFlatClearProbe(120.0f);
		skyFloor.centerHitSky = true;
		Require(EvaluateGeometry(rax, skyFloor, &reason) == NativeResult::Invalid && reason == RejectReason::SkySurface,
			"GEO-14 skybox surface rejected");

		// Hull obstruction & entity AABB overlap
		GeometricProbeInput blockedHull = MakeFlatClearProbe(120.0f);
		blockedHull.hullClear = false;
		Require(EvaluateGeometry(rax, blockedHull, &reason) == NativeResult::Invalid && reason == RejectReason::HullObstructed,
			"GEO-15 hull collision with world/building/prop rejected");

		GeometricProbeInput overlapEnt = MakeFlatClearProbe(120.0f);
		overlapEnt.overlapsBlockingEntity = true;
		Require(EvaluateGeometry(rax, overlapEnt, &reason) == NativeResult::Invalid && reason == RejectReason::EntityOverlap,
			"GEO-16 explicit entity AABB overlap rejected");

		// 3D AABB overlap helper boundary
		const Box3D boxA{0.0f, 0.0f, 10.0f, 100.0f, 100.0f, 210.0f};
		const Box3D boxOverlap{99.0f, 50.0f, 50.0f, 150.0f, 120.0f, 150.0f};
		const Box3D boxTouch{100.0f, 50.0f, 50.0f, 150.0f, 120.0f, 150.0f};
		const Box3D boxAbove{20.0f, 20.0f, 211.0f, 80.0f, 80.0f, 300.0f};
		Require(BoxesOverlap3D(boxA, boxOverlap), "GEO-17 intersecting 3D boxes overlap");
		Require(!BoxesOverlap3D(boxA, boxTouch), "GEO-18 edge-touching 3D boxes do not overlap");
		Require(!BoxesOverlap3D(boxA, boxAbove), "GEO-19 vertically separated 3D boxes do not overlap");

		// Range and enemy proximity rules (CEmpGameRules::CanBuildAt / GetAllObstructions parity)
		GeometricProbeInput tooFar = MakeFlatClearProbe(120.0f);
		tooFar.cvDistance = 5000.0f;
		tooFar.nearestFriendlyDist = 4500.0f;
		Require(EvaluateGeometry(rax, tooFar, &reason) == NativeResult::Invalid && reason == RejectReason::OutOfBuildRange,
			"GEO-20 >3950 HU from CV and teammates rejected");

		tooFar.skipRange = true;
		Require(EvaluateGeometry(rax, tooFar, &reason) == NativeResult::Valid && reason == RejectReason::None,
			"GEO-21 skipRange allows remote factory site scan beyond 4000 HU");

		GeometricProbeInput forwardFriend = MakeFlatClearProbe(120.0f);
		forwardFriend.cvDistance = 8000.0f;
		forwardFriend.nearestFriendlyDist = 1500.0f;
		Require(EvaluateGeometry(rax, forwardFriend, &reason) == NativeResult::Valid,
			"GEO-22 living teammate within 3950 HU enables forward placement");

		GeometricProbeInput enemyNear = MakeFlatClearProbe(120.0f);
		enemyNear.cvDistance = 2000.0f; // > 1000 HU from CV
		enemyNear.nearestEnemyDist = 900.0f;
		Require(EvaluateGeometry(rax, enemyNear, &reason) == NativeResult::Invalid && reason == RejectReason::EnemyTooClose,
			"GEO-23 enemy within 1050 HU blocks placement when >1000 HU from CV");

		enemyNear.skipRange = true;
		Require(EvaluateGeometry(rax, enemyNear, &reason) == NativeResult::Invalid && reason == RejectReason::EnemyTooClose,
			"GEO-24 skipRange still enforces enemy proximity (matches native ~0x8 mask)");

		GeometricProbeInput cvCloseOverride = MakeFlatClearProbe(120.0f);
		cvCloseOverride.cvDistance = 800.0f; // <= 1000 HU from own CV
		cvCloseOverride.nearestEnemyDist = 700.0f;
		Require(EvaluateGeometry(rax, cvCloseOverride, &reason) == NativeResult::Valid,
			"GEO-25 within 1000 HU of own CV ignores distant enemy check (Empires CanBuildAt rule)");

		GeometricProbeInput preGame = MakeFlatClearProbe(120.0f);
		preGame.matchLive = false;
		Require(EvaluateGeometry(rax, preGame, &reason) == NativeResult::Invalid && reason == RejectReason::NotMatchLive,
			"GEO-26 pre-game matchLive=false rejected");

		GeometricProbeInput nonFinite = MakeFlatClearProbe(120.0f);
		nonFinite.originZ = std::numeric_limits<float>::quiet_NaN();
		Require(EvaluateGeometry(rax, nonFinite, &reason) == NativeResult::Invalid && reason == RejectReason::InvalidOrigin,
			"GEO-27 NaN origin rejected");
	}

	// 4. Rejection cache, escalating backoff, and EmpiresSpatial::Select integration.
	{
		Require(SpotRejectionTtlSeconds(1) == 60.0f &&
			SpotRejectionTtlSeconds(2) == 120.0f &&
			SpotRejectionTtlSeconds(3) == 240.0f &&
			SpotRejectionTtlSeconds(4) == 300.0f &&
			SpotRejectionTtlSeconds(10) == 300.0f,
			"BACKOFF-1 per-spot TTL escalates 60 -> 120 -> 240 -> 300 s cap");

		RejectedSpotCache cache;
		cache.Record(1, 2, 1000.0f, 2000.0f, 100.0f, 50.0f); // NF Barracks radius ~227.5 HU
		Require(cache.Size() == 1, "BACKOFF-2 recorded one rejected spot");
		Require(cache.IsBlocked(1, 1050.0f, 2050.0f, 104.0f, 55.0f),
			"BACKOFF-3 nearby point for same building type is suppressed");
		Require(!cache.IsBlocked(1, 1400.0f, 2000.0f, 100.0f, 55.0f),
			"BACKOFF-4 point outside suppression radius remains eligible");
		Require(!cache.IsBlocked(1, 1000.0f, 2000.0f, 300.0f, 55.0f),
			"BACKOFF-5 different map elevation (>128 HU Z delta) is not cross-blocked");
		Require(!cache.IsBlocked(8, 1000.0f, 2000.0f, 100.0f, 55.0f),
			"BACKOFF-6 rejected barracks spot does not block unrelated turret type");
		Require(!cache.IsBlocked(1, 1000.0f, 2000.0f, 100.0f, 111.0f),
			"BACKOFF-7 spot unblocks automatically after 60 s TTL");

		// Second rejection at same spot escalates TTL to 120 s.
		cache.Record(1, 2, 1010.0f, 2010.0f, 100.0f, 80.0f);
		Require(cache.Size() == 1, "BACKOFF-8 repeat rejection merges into existing entry");
		Require(cache.IsBlocked(1, 1000.0f, 2000.0f, 100.0f, 195.0f),
			"BACKOFF-9 escalated 120 s TTL still active at t=195");
		Require(!cache.IsBlocked(1, 1000.0f, 2000.0f, 100.0f, 201.0f),
			"BACKOFF-10 escalated TTL expires at t=201");

		// Clock jump backwards (map reset) prunes stale entries.
		cache.Prune(10.0f);
		Require(cache.Empty(), "BACKOFF-11 backward clock jump clears stale map entries");

		// Bounded capacity prevents unbounded growth.
		for (int i = 0; i < 50; ++i)
			cache.Record(1, 2, float(i) * 1000.0f, 0.0f, 0.0f, 100.0f + float(i));
		Require(cache.Size() == kMaxRejectedSpots, "BACKOFF-12 cache stays bounded at kMaxRejectedSpots");

		// End-to-end EmpiresSpatial::Select stepping past a server-rejected spot (no-build zone loop guard).
		EmpiresSpatial::Source source;
		source.available = true;
		source.samples.push_back({{100.0f, 0.0f, 0.0f}, 1});  // P0: closest, sits in invisible no-build zone
		source.samples.push_back({{150.0f, 0.0f, 0.0f}, 2});  // P0b: right next to P0 (also inside no-build)
		source.samples.push_back({{500.0f, 0.0f, 0.0f}, 3});  // P1: clean fallback candidate

		EmpiresSpatial::Request req;
		req.origin = {0.0f, 0.0f, 0.0f};
		req.radius = 1024.0f;
		req.buildingType = 1;

		// Pass 1: nothing rejected yet -> selects closest P0.
		RejectedSpotCache spotCache;
		req.rejectedSpots = &spotCache;
		req.now = 10.0f;
		auto firstPass = EmpiresSpatial::Select(req, source, [](const EmpiresSpatial::Point&, EmpiresNativePlacement::Diagnostics&) {
			return ResolveWithFallback(NativeResult::Unavailable, UnavailableReason::UnsupportedPlatform,
				[](RejectReason& r) { r = RejectReason::None; return NativeResult::Valid; }).result;
		});
		Require(firstPass.status == EmpiresSpatial::Status::Found && firstPass.selected.areaId == 1,
			"SELECT-1 first pass picks closest candidate P0");

		// Server rejects emp_build at P0 -> record in RejectedSpotCache.
		spotCache.Record(1, 2, firstPass.selected.origin.x, firstPass.selected.origin.y, firstPass.selected.origin.z, 10.5f);

		// Pass 2: retry at t=16 -> P0 and P0b are skipped, P1 is chosen immediately!
		req.now = 16.0f;
		auto secondPass = EmpiresSpatial::Select(req, source, [](const EmpiresSpatial::Point&, EmpiresNativePlacement::Diagnostics&) {
			return ResolveWithFallback(NativeResult::Unavailable, UnavailableReason::UnsupportedPlatform,
				[](RejectReason& r) { r = RejectReason::None; return NativeResult::Valid; }).result;
		});
		Require(secondPass.status == EmpiresSpatial::Status::Found &&
			secondPass.selected.areaId == 3 && secondPass.rejectedSkipped == 2,
			"SELECT-2 second pass skips rejected P0/P0b cluster and advances to P1");

		// Native Invalid in Select still rejects without fallback override.
		req.rejectedSpots = nullptr;
		auto nativeBlocked = EmpiresSpatial::Select(req, source, [](const EmpiresSpatial::Point&, EmpiresNativePlacement::Diagnostics&) {
			return ResolveWithFallback(NativeResult::Invalid, UnavailableReason::None,
				[](RejectReason& r) { r = RejectReason::None; return NativeResult::Valid; }).result;
		});
		Require(nativeBlocked.status == EmpiresSpatial::Status::NoResult && nativeBlocked.invalid == 3,
			"SELECT-3 native Invalid never turns into Found via fallback");
	}

	std::cout << "PASS placement fallback policy\n";
	return 0;
}
