#include "bot_empires_vehicle_gate_wall.h"

#include <cmath>
#include <cstdio>

namespace
{

int g_failed = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failed;
	}
}

void TestVehicleClipClassification()
{
	using namespace EmpiresVehicleGateWall;

	Expect(IsVehicleClipClassName("func_vehicleclip"), "func_vehicleclip recognized");
	Expect(IsVehicleClipClassName("func_clip_vphysics"), "func_clip_vphysics recognized");
	Expect(!IsVehicleClipClassName("func_movelinear"), "func_movelinear is not a vehicle clip");
	Expect(!IsVehicleClipClassName("func_brush"), "func_brush is not a vehicle clip");
	Expect(!IsVehicleClipClassName(nullptr), "nullptr clip class rejected");

	// func_vehicleclip requires no FSOLID_NOT_SOLID.
	Expect(IsActiveVehicleClipEntity("func_vehicleclip", true, false, false, false, nullptr),
		"solid func_vehicleclip is active");
	Expect(!IsActiveVehicleClipEntity("func_vehicleclip", true, true, false, false, nullptr),
		"FSOLID_NOT_SOLID func_vehicleclip is inactive");
	Expect(!IsActiveVehicleClipEntity("func_vehicleclip", false, false, false, false, nullptr),
		"SOLID_NONE func_vehicleclip is inactive");

	// func_clip_vphysics (CFuncVPhysicsClip::Spawn @ 0x5d6460) ALWAYS has FSOLID_NOT_SOLID,
	// and toggles via m_bDisabled (+0x358).
	Expect(IsActiveVehicleClipEntity("func_clip_vphysics", true, true, true, false, nullptr),
		"DMZ tunnel_vphysics_clip with FSOLID_NOT_SOLID and m_bDisabled=0 is active");
	Expect(IsActiveVehicleClipEntity("func_clip_vphysics", true, true, false, false, ""),
		"func_clip_vphysics with empty filterName is active");
	Expect(!IsActiveVehicleClipEntity("func_clip_vphysics", true, true, true, true, nullptr),
		"disabled func_clip_vphysics (m_bDisabled=1) is inactive");
	Expect(!IsActiveVehicleClipEntity("func_clip_vphysics", true, true, true, false, "props_only_filter"),
		"filtered func_clip_vphysics is ignored conservatively");
	Expect(!IsActiveVehicleClipEntity("func_clip_vphysics", false, true, true, false, nullptr),
		"SOLID_NONE func_clip_vphysics is inactive");
}

void TestThinBarrierAndPartialDeadEndProbe()
{
	using namespace EmpiresVehicleGateWall;

	Expect(IsThinVehicleEdgeBarrier(true, false, false, true, 0.0f, true),
		"solid movable gate is a thin vehicle edge barrier");
	Expect(!IsThinVehicleEdgeBarrier(true, false, false, false, 0.0f, true),
		"non-solid movable gate is not a barrier");
	Expect(IsThinVehicleEdgeBarrier(false, true, false, true, 36.0f, true),
		"unfinished 36 HU emp_eng_walls is a thin vehicle edge barrier");
	Expect(IsThinVehicleEdgeBarrier(false, true, false, true, 96.0f, true),
		"finished 96 HU emp_eng_walls is a thin vehicle edge barrier");
	Expect(!IsThinVehicleEdgeBarrier(false, true, false, true, 12.0f, true),
		"flat <=18 HU wall stub is drivable");
	Expect(!IsThinVehicleEdgeBarrier(false, true, false, true, 96.0f, false),
		"wall detour cvar off disables engineer wall edge barrier");
	Expect(IsThinVehicleEdgeBarrier(false, false, true, true, 0.0f, false),
		"built emp_eng_map_model barricade is a thin vehicle edge barrier");

	// DMZ door_tunnel2_east (x=3872): frontier near=(3925, -2625, 1440), goal midflag=(0, -2624, 1560).
	float ex = 0.0f, ey = 0.0f, ez = 0.0f;
	const bool ok = ComputePartialDeadEndProbe(3925.0f, -2625.0f, 1440.0f,
		0.0f, -2624.0f, 1560.0f, kDefaultPartialDeadEndProbeHU, ex, ey, ez);
	Expect(ok, "DMZ door_tunnel2_east local probe succeeds");
	Expect(ex < 3858.0f && ex > 3350.0f, "DMZ 550 HU local probe crosses door_tunnel2_east at x=3872");
	Expect(std::fabs(ey - (-2624.86f)) < 1.0f, "DMZ local probe stays aligned along tunnel Y");

	Expect(ShouldRejectBarrierDeadEndPartial(false, true, true),
		"rejects partial path dead-ending into a closed door/wall");
	Expect(!ShouldRejectBarrierDeadEndPartial(false, true, false),
		"preserves legitimate partial path on open cliff plateau");
	Expect(!ShouldRejectBarrierDeadEndPartial(true, true, true),
		"never rejects a full path");

	// Stale route-keep must abort when a placed wall or blocked edge hits the old route.
	Expect(ShouldKeepPreviousRouteOnFailedReplan(true, true, false, 5, false, false, false),
		"keeps healthy route on transient off-mesh slide");
	Expect(!ShouldKeepPreviousRouteOnFailedReplan(true, true, false, 5, true, false, false),
		"drops route when wallOrQuarantineInvalidated fired");
	Expect(!ShouldKeepPreviousRouteOnFailedReplan(true, true, false, 5, false, true, false),
		"drops route when blocked vehicle edge is on route");
	Expect(!ShouldKeepPreviousRouteOnFailedReplan(true, true, false, 5, false, false, true),
		"drops route when engineer wall is ahead on route");
	Expect(!ShouldKeepPreviousRouteOnFailedReplan(true, false, false, 5, false, false, false),
		"drops route when goal shifted");
}

void TestUnreachableGoalCache()
{
	using namespace EmpiresVehicleGateWall;

	VehicleUnreachableGoalCache cache;
	cache.Reset();

	Expect(!cache.IsFlagBlocked(2, 113, 100ULL, 5u, 10.0f, 574), "cold flag not blocked");
	// Single wedged vehicle blocks the flag for itself without poisoning teammates.
	cache.MarkFlagBlocked(2, 113, 100ULL, 5u, 10.0f, 574, 45.0f);
	Expect(cache.IsFlagBlocked(2, 113, 100ULL, 5u, 20.0f, 574), "reporting vehicle sees its own flag block");
	Expect(!cache.IsFlagBlocked(2, 113, 100ULL, 5u, 20.0f, 312), "single wedged vehicle does not poison teammate");
	// Repeat report from same vehicle still stays single-reporter.
	cache.MarkFlagBlocked(2, 113, 100ULL, 5u, 21.0f, 574, 45.0f);
	Expect(!cache.IsFlagBlocked(2, 113, 100ULL, 5u, 22.0f, 312), "repeat report from same vehicle does not escalate to team");
	// Second distinct vehicle confirms closed gate -> team-wide suppression.
	cache.MarkFlagBlocked(2, 113, 100ULL, 5u, 22.0f, 312, 45.0f);
	Expect(cache.IsFlagBlocked(2, 113, 100ULL, 5u, 25.0f, 999), "2nd distinct vehicle escalates to team-wide flag block");
	Expect(!cache.IsFlagBlocked(3, 113, 100ULL, 5u, 25.0f, 999), "team 2 flag block does not leak to team 3");
	Expect(!cache.IsFlagBlocked(2, 113, 101ULL, 5u, 25.0f, 999), "navWorldEpoch change (door opened) immediately clears flag block");
	Expect(!cache.IsFlagBlocked(2, 113, 100ULL, 6u, 25.0f, 999), "blockGen change immediately clears flag block");
	Expect(!cache.IsFlagBlocked(2, 113, 100ULL, 5u, 67.5f, 999), "TTL expiry clears flag block");

	cache.MarkPointBlocked(2, -12032.0f, 6336.0f, 100ULL, 5u, 10.0f, 574, 30.0f);
	Expect(cache.IsPointBlocked(2, -12000.0f, 6350.0f, 100ULL, 5u, 25.0f, 574),
		"nearby point within 1 quantized cell matches blocked goal for reporter");
	Expect(!cache.IsPointBlocked(2, -12000.0f, 6350.0f, 100ULL, 5u, 25.0f, 312),
		"single reporter does not block point for teammate");
	cache.MarkPointBlocked(2, -12032.0f, 6336.0f, 100ULL, 5u, 25.0f, 312, 30.0f);
	Expect(cache.IsPointBlocked(2, -12000.0f, 6350.0f, 100ULL, 5u, 26.0f, 999),
		"2nd distinct vehicle escalates to team-wide point block");
	Expect(!cache.IsPointBlocked(2, 0.0f, 13248.0f, 100ULL, 5u, 26.0f, 999),
		"distant northflag not affected by BE base block");
	Expect(!cache.IsPointBlocked(2, -12000.0f, 6350.0f, 101ULL, 5u, 26.0f, 999),
		"navWorldEpoch change immediately clears blocked point");

	// Per-vehicle epoch-scoped skip (including blockGen == 0 -> 1 at map start).
	Expect(IsEpochScopedSkipActive(15.0f, 40.0f, true, 100ULL, 0u, 100ULL, 0u),
		"epoch-scoped skip stays active while door remains closed (blockGen=0)");
	Expect(!IsEpochScopedSkipActive(15.0f, 40.0f, true, 100ULL, 0u, 100ULL, 1u),
		"epoch-scoped skip clears immediately when blockGen advances 0 -> 1 (gate opened)");
	Expect(!IsEpochScopedSkipActive(15.0f, 40.0f, true, 100ULL, 0u, 101ULL, 0u),
		"epoch-scoped skip clears immediately when navWorldEpoch advances (gate/clip changed)");
	Expect(!IsEpochScopedSkipActive(40.1f, 40.0f, true, 100ULL, 0u, 100ULL, 0u),
		"epoch-scoped skip expires after TTL");
	Expect(IsEpochScopedSkipActive(15.0f, 40.0f, false, 100ULL, 0u, 101ULL, 1u),
		"non-epoch-scoped skip (e.g. sight-timeout push hold) survives gate epoch change");
}

} // namespace

int main()
{
	TestVehicleClipClassification();
	TestThinBarrierAndPartialDeadEndProbe();
	TestUnreachableGoalCache();

	if (g_failed != 0)
	{
		std::fprintf(stderr, "bot_empires_vehicle_gate_wall_test: %d FAILED\n", g_failed);
		return 1;
	}
	std::printf("bot_empires_vehicle_gate_wall_test: all tests passed\n");
	return 0;
}
