#include "bot_empires_vehicle_flag_capture.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace EmpiresVehicleFlagCap;

namespace
{
int g_failures = 0;

void Check(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

void TestEffectivePlayersRequired()
{
	// Mirrors CEmpCapPoint::BrushThink (0x623351) clamping to team player count.
	Check(EffectivePlayersRequired(1, true, 8) == 1, "req=1 with 8 players -> 1");
	Check(EffectivePlayersRequired(2, true, 8) == 2, "req=2 with 8 players -> 2");
	Check(EffectivePlayersRequired(3, true, 2) == 2, "req=3 clamped to teamSize=2");
	Check(EffectivePlayersRequired(5, true, 1) == 1, "req=5 clamped to teamSize=1");
	Check(EffectivePlayersRequired(0, true, 8) == 0, "explicit req=0 disabled tutorial flag -> 0");
	Check(EffectivePlayersRequired(-1, false, 8) == 1, "unknown req defaults to 1");
}

void TestDesiredVehicleCapturers()
{
	// emp_vehicletraining_2013: arena mode, 0 foot infantry, 507x479 (req=1) and 507x546 (req=2).
	Check(ComputeDesiredVehicleCapturers(true, true, false, true, 1, 0, 507.0f, 479.0f) == 2,
		"vehicletraining req=1 507x479 arena -> 2 capturers (1 primary + 1 backup, rest overwatch)");
	Check(ComputeDesiredVehicleCapturers(true, true, false, true, 2, 0, 507.0f, 546.0f) == 2,
		"vehicletraining req=2 507x546 arena -> 2 capturers");

	// Small 300x300 flag with req=1 -> only 1 vehicle fits cleanly.
	Check(ComputeDesiredVehicleCapturers(true, true, false, true, 1, 0, 300.0f, 300.0f) == 1,
		"small 300x300 flag req=1 -> 1 capturer");

	// Huge 1536x2256 flag (emp_dmz_b1 Bridge) with req=2 -> up to 3 vehicles.
	Check(ComputeDesiredVehicleCapturers(true, true, false, false, 2, 0, 1536.0f, 2256.0f) == 3,
		"huge bridge flag req=2 foot=0 -> 3 capturers");

	// Standard Commander map: friendly foot infantry already satisfy playersRequired -> 0 vehicle capturers.
	Check(ComputeDesiredVehicleCapturers(true, true, false, false, 1, 1, 500.0f, 500.0f) == 0,
		"standard map footNear >= req -> vehicles stay on outer overwatch");
	Check(ComputeDesiredVehicleCapturers(true, true, false, false, 2, 2, 500.0f, 500.0f) == 0,
		"standard map footNear=2 == req=2 -> 0 vehicle capturers");
	// Standard map with partial foot infantry (1 of 2 needed): 1-2 tanks help finish capture.
	Check(ComputeDesiredVehicleCapturers(true, true, false, false, 2, 1, 500.0f, 500.0f) == 2,
		"standard map footNear=1 < req=2 -> combat tanks assist capture");

	// Own flag attacked: if no foot infantry defending, 2 vehicles contest; if foot defending, 0.
	Check(ComputeDesiredVehicleCapturers(true, false, true, false, 1, 0, 500.0f, 500.0f) == 2,
		"attacked own flag with 0 foot -> vehicles contest");
	Check(ComputeDesiredVehicleCapturers(true, false, true, false, 1, 1, 500.0f, 500.0f) == 0,
		"attacked own flag with foot defender -> vehicles stay overwatch");

	// CVar disabled or flag owned and unattacked -> 0.
	Check(ComputeDesiredVehicleCapturers(false, true, false, true, 1, 0, 507.0f, 479.0f) == 0,
		"cvar disabled -> 0");
	Check(ComputeDesiredVehicleCapturers(true, false, false, true, 1, 0, 507.0f, 479.0f) == 0,
		"already owned & unattacked -> 0");
}

void TestEligibilityAndAntiRunaway()
{
	// Standard map: combat tank eligible, Spawn APC stays in protected apc-cover-park.
	Check(IsVehicleEligibleToInitiateCapture(true, false, false, false, false, false),
		"combat tank eligible on standard map");
	Check(!IsVehicleEligibleToInitiateCapture(true, false, false, true, false, false),
		"spawn APC stays in apc-cover-park on standard map");
	// Arena mode (emp_vehicletraining_2013): APC also eligible to capture.
	Check(IsVehicleEligibleToInitiateCapture(true, false, false, true, true, false),
		"spawn APC eligible in commanderless vehicle arena");
	// CV, Bill Nye, retreating never initiate flag cap.
	Check(!IsVehicleEligibleToInitiateCapture(true, true, false, false, true, false), "CV excluded");
	Check(!IsVehicleEligibleToInitiateCapture(true, false, true, false, true, false), "Bill Nye excluded");
	Check(!IsVehicleEligibleToInitiateCapture(true, false, false, false, true, true), "retreating excluded");

	// Anti-runaway rule: even an overwatch tank or APC pushed onto an uncaptured flag by a human holds!
	Check(ShouldHoldCurrentPositionInsideFlag(true, true, true, false, false, false, false),
		"pushed onto uncaptured flag -> hold inside brush instead of running away");
	Check(ShouldHoldCurrentPositionInsideFlag(true, true, false, true, false, false, false),
		"inside attacked own flag -> hold inside brush");
	Check(!ShouldHoldCurrentPositionInsideFlag(true, true, false, false, false, false, false),
		"once flag is owned & uncontested -> release hold immediately");
	Check(!ShouldHoldCurrentPositionInsideFlag(true, false, true, false, false, false, false),
		"outside brush -> not holding inside");
	Check(!ShouldHoldCurrentPositionInsideFlag(true, true, true, false, false, false, true),
		"retreating vehicle allowed to leave flag");
}

void TestCombatWeaveSuppression()
{
	// Armed rotatable-turret tanks (Light/Med/Heavy/AFV/APC) stay on flag while firing turret.
	Check(ShouldSuppressCombatWeaveWhileCapturingFlag(true, 5, false, false, false),
		"NF Heavy holds inside flag while shooting");
	Check(ShouldSuppressCombatWeaveWhileCapturingFlag(true, 13, false, false, false),
		"BE Heavy holds inside flag while shooting");
	Check(ShouldSuppressCombatWeaveWhileCapturingFlag(true, 1, false, false, false),
		"NF APC holds inside flag while shooting");
	// Hull-fixed Artillery (4/12), Jeep (0/8), pitch-clamped, run-over, or retreating may move.
	Check(!ShouldSuppressCombatWeaveWhileCapturingFlag(true, 4, false, false, false),
		"NF Artillery has fixed cannon -> allowed to move");
	Check(!ShouldSuppressCombatWeaveWhileCapturingFlag(true, 12, false, false, false),
		"BE Artillery has fixed cannon -> allowed to move");
	Check(!ShouldSuppressCombatWeaveWhileCapturingFlag(true, 13, true, false, false),
		"pitchLimitDown -> allowed to back off");
	Check(!ShouldSuppressCombatWeaveWhileCapturingFlag(true, 13, false, true, false),
		"runOver -> allowed to move");
	Check(!ShouldSuppressCombatWeaveWhileCapturingFlag(true, 13, false, false, true),
		"retreating -> allowed to leave");
	Check(!ShouldSuppressCombatWeaveWhileCapturingFlag(false, 13, false, false, false),
		"not holding inside brush -> normal combat weave");
}

void TestCandidatePointsInsideBrush()
{
	// emp_vehicletraining_2013 Capture Point 2: X=[-480.3, 26.9], Y=[-11897.0, -11418.1]
	float pts[17][2];
	const int n = BuildInZoneCandidatePoints2D(-480.3f, -11897.0f, 26.9f, -11418.1f, 90.0f, pts, 17);
	Check(n >= 9, "generates center + flanking ring candidates");
	const float inset = ComputeBrushSeatInset(507.2f, 478.9f);
	for (int i = 0; i < n; ++i)
	{
		Check(pts[i][0] >= -480.3f + inset - 0.1f && pts[i][0] <= 26.9f - inset + 0.1f,
			"candidate X strictly inside inset brush bounds");
		Check(pts[i][1] >= -11897.0f + inset - 0.1f && pts[i][1] <= -11418.1f - inset + 0.1f,
			"candidate Y strictly inside inset brush bounds");
	}
	// Candidate 1 and 2 should flank on opposite sides of center (> 200 HU apart for Heavy Tanks).
	const float flankSep = Dist2DXY(pts[1][0], pts[1][1], pts[2][0], pts[2][1]);
	Check(flankSep >= 220.0f, "first two flanking candidates are well separated around central flagpole");
}

void TestSlotRegistryQuotaHysteresisAndCache()
{
	FlagCaptureSlotRegistry reg;
	const float now = 100.0f;

	// 2 tanks claim slots on flag 77 (quota = 2); 3rd tank farther away gets overwatch.
	Check(reg.CanClaimOrKeepSlot(3, 77, 201, 800.0f, false, false, 2, now), "veh 201 claims slot 1");
	reg.Claim(3, 77, 201, -350.0f, -11650.0f, -6280.0f, 800.0f, false, false, now);

	Check(reg.CanClaimOrKeepSlot(3, 77, 202, 950.0f, false, false, 2, now), "veh 202 claims slot 2");
	reg.Claim(3, 77, 202, -100.0f, -11650.0f, -6280.0f, 950.0f, false, false, now);

	Check(!reg.CanClaimOrKeepSlot(3, 77, 203, 1100.0f, false, false, 2, now),
		"veh 203 beyond quota=2 holds outer overwatch");

	// Anti-ping-pong hysteresis: veh 203 at 750 HU (only 200 HU closer than 202's 950 HU < 350 HU hysteresis)
	// must NOT steal veh 202's active claim.
	Check(!reg.CanClaimOrKeepSlot(3, 77, 203, 750.0f, false, false, 2, now + 0.5f),
		"350 HU hysteresis prevents ping-pong takeover");

	// But if veh 203 is ALREADY pushed inside the brush (insideBrush=true), it ALWAYS keeps its slot!
	Check(reg.CanClaimOrKeepSlot(3, 77, 203, 50.0f, true, false, 2, now + 0.5f),
		"pushed tank insideBrush=true never evicted even when quota full");

	// Spacing check around flagpole for Heavy Tank (width=218 -> minSpacing=242 HU).
	const float spacing = MinCapSpotSpacing(218.0f);
	Check(!reg.IsSpotSpacingClear(3, 77, 204, -340.0f, -11640.0f, now + 0.5f, spacing),
		"rejects overlapping spot near veh 201");
	Check(reg.IsSpotSpacingClear(3, 77, 204, -225.0f, -11390.0f, now + 0.5f, spacing),
		"accepts well-separated spot inside brush");
	Check(reg.IsSpotSpacingClear(3, 77, 202, -100.0f, -11650.0f, now + 0.5f, spacing),
		"two Heavy Tanks 250 HU apart on opposite sides of flagpole clear minSpacing=242 HU");

	// Combat tank outranks approaching APC.
	reg.Clear();
	reg.Claim(3, 77, 301, -350.0f, -11650.0f, -6280.0f, 500.0f, false, true, now); // APC
	Check(reg.CanClaimOrKeepSlot(3, 77, 302, 1200.0f, false, false, 1, now),
		"combat tank outranks approaching APC");

	// Unreachable flag cache (emp_coast bunker) respects 30 s TTL and navEpoch invalidation.
	Check(!reg.IsFlagCachedUnreachable(2, 55, now, 10), "not cached initially");
	reg.MarkFlagUnreachable(2, 55, now, 10);
	Check(reg.IsFlagCachedUnreachable(2, 55, now + 15.0f, 10), "cached within 30 s on same navEpoch");
	Check(!reg.IsFlagCachedUnreachable(2, 55, now + 15.0f, 11), "invalidated on navEpoch change");
	Check(!reg.IsFlagCachedUnreachable(2, 55, now + 31.0f, 10), "expired after 30 s");
}

void TestRuntimeStallEscalation()
{
	RuntimeState st;
	st.ResetForFlag(77, 10.0f);
	st.activeInZoneGoal = true;
	st.spotX = -350.0f;
	st.spotY = -11650.0f;

	Check(st.TickProgress(10.0f, 900.0f, false) == 0, "initial tick ok");
	Check(st.TickProgress(20.0f, 850.0f, false) == 0, "10 s < 18 s -> still ok");
	Check(st.TickProgress(28.5f, 840.0f, false) == 1, "18.5 s without 100 HU gain -> stage 1 re-pick");
	Check(st.IsSpotMarkedBad(-350.0f, -11650.0f), "stalled spot marked bad");
	Check(!st.activeInZoneGoal, "stage 1 clears active spot for re-pick");

	// Second stall on a different spot escalates to stage 2 (45 s overwatch fallback).
	st.activeInZoneGoal = true;
	st.spotX = -100.0f;
	st.spotY = -11650.0f;
	Check(st.TickProgress(30.0f, 800.0f, false) == 0, "2nd attempt start");
	Check(st.TickProgress(48.5f, 790.0f, false) == 2, "2nd stall -> stage 2 fallback overwatch");
	Check(st.overwatchFallbackUntil > 90.0f, "overwatch fallback lasts 45 s");
}
} // namespace

int main()
{
	TestEffectivePlayersRequired();
	TestDesiredVehicleCapturers();
	TestEligibilityAndAntiRunaway();
	TestCombatWeaveSuppression();
	TestCandidatePointsInsideBrush();
	TestSlotRegistryQuotaHysteresisAndCache();
	TestRuntimeStallEscalation();

	if (g_failures > 0)
	{
		std::fprintf(stderr, "vehicle_flag_capture_test: %d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("vehicle_flag_capture_test: PASS\n");
	return 0;
}
