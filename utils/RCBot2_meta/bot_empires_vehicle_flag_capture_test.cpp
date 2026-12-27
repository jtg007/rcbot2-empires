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
	float pts[kMaxCapSpotCandidates][2];
	const int n = BuildInZoneCandidatePoints2D(-480.3f, -11897.0f, 26.9f, -11418.1f, 90.0f, 2, pts, kMaxCapSpotCandidates);
	Check(n >= 9, "generates center + flanking ring candidates");
	const float inset = ComputeBrushSeatInset(507.2f, 478.9f);
	for (int i = 0; i < n; ++i)
	{
		Check(pts[i][0] >= -480.3f + inset - 0.1f && pts[i][0] <= 26.9f - inset + 0.1f,
			"candidate X strictly inside inset brush bounds");
		Check(pts[i][1] >= -11897.0f + inset - 0.1f && pts[i][1] <= -11418.1f - inset + 0.1f,
			"candidate Y strictly inside inset brush bounds");
	}
	// The first two spots flank the center far enough apart for two Heavy Tanks.
	const float flankSep = Dist2DXY(pts[0][0], pts[0][1], pts[1][0], pts[1][1]);
	Check(flankSep >= MinCapSpotSpacing(218.0f), "first two flanking candidates fit two Heavy Tanks");

	// A lone capturer still tries the center first.
	const int lone = BuildInZoneCandidatePoints2D(-480.3f, -11897.0f, 26.9f, -11418.1f, 90.0f, 1, pts, kMaxCapSpotCandidates);
	Check(lone >= 9 && Dist2DXY(pts[0][0], pts[0][1], -226.7f, -11657.55f) < 1.0f, "lone capturer takes the center first");
}

// Run 20261227-203928: with the center taken, all 17 spots failed the spacing check for the second tank.
void TestSecondHeavyFitsWhereverTheFirstStands()
{
	const float spacing = MinCapSpotSpacing(218.0f);
	const float minX = -480.3f, minY = -11897.0f, maxX = 26.9f, maxY = -11418.1f;
	float pts[kMaxCapSpotCandidates][2];
	const int n = BuildInZoneCandidatePoints2D(minX, minY, maxX, maxY, 90.0f, 2, pts, kMaxCapSpotCandidates);
	for (int first = 0; first <= n; ++first)
	{
		// first == n: a tank holding exactly on the center.
		const float hx = first < n ? pts[first][0] : 0.5f * (minX + maxX);
		const float hy = first < n ? pts[first][1] : 0.5f * (minY + maxY);
		FlagCaptureSlotRegistry reg;
		reg.Claim(3, 117, 201, hx, hy, -6240.0f, 0.0f, true, false, 100.0f);
		bool fits = false;
		for (int i = 0; i < n && !fits; ++i)
			fits = reg.IsSpotSpacingClear(3, 117, 202, pts[i][0], pts[i][1], 100.5f, spacing);
		Check(fits, "a second Heavy finds a spot beside the first");
	}
}

void TestFlagDefenceChoice()
{
	// Tanks 27,000 HU away do not turn around for an attacked home flag while the front is open.
	Check(!IsFlagDefenceWorthwhile(27000.0f, 0, false), "too far to arrive in time");
	Check(IsFlagDefenceWorthwhile(6000.0f, 0, false), "near tank defends");
	Check(!IsFlagDefenceWorthwhile(6000.0f, kDefendFlagMaxVehicles, false), "two closer tanks are enough");
	Check(IsFlagDefenceWorthwhile(13000.0f, 1, true) && !IsFlagDefenceWorthwhile(13000.0f, 1, false),
		"a tank already on its way does not flip at the limit");

	const float home = FrontScore(2000.0f, true, false);
	const float front = FrontScore(25000.0f, false, false);
	Check(front < home, "open front beats a pointless defence");
	Check(home < 1.0e9f, "a pointless defence stays selectable as the only choice");
	Check(FrontScore(9000.0f, true, true) < FrontScore(8000.0f, false, false), "worthwhile defence gets its bonus");

	FlagCaptureSlotRegistry reg;
	reg.Claim(2, 109, 1, 0.0f, 0.0f, 0.0f, 900.0f, false, false, 10.0f);
	reg.Claim(2, 109, 2, 0.0f, 0.0f, 0.0f, 9000.0f, false, false, 10.0f);
	reg.Claim(3, 109, 3, 0.0f, 0.0f, 0.0f, 100.0f, false, false, 10.0f);
	Check(reg.CountCloserClaims(2, 109, 4, 5000.0f, 11.0f) == 1, "counts only closer teammates");
	Check(reg.CountCloserClaims(2, 109, 1, 5000.0f, 11.0f) == 0, "does not count itself");
}

void TestFootFirst()
{
	FootFirstWatch w;
	Check(!w.Update(-1, 0.0f, 24000.0f, 100.0f), "no open flag: walk to the factory");
	Check(!w.Update(119, 2600.0f, 24000.0f, 100.0f), "flag too far for a detour on foot");
	Check(!w.Update(119, 400.0f, 3000.0f, 100.0f), "factory is close: buy first");
	Check(w.Update(119, 468.0f, 24000.0f, 100.0f), "flag next to the bot comes first");
	Check(w.Update(119, 100.0f, 24000.0f, 174.0f), "still within the time limit");
	Check(!w.Update(119, 100.0f, 24000.0f, 176.0f), "time is up: walk to the factory");
	Check(!w.Update(119, 100.0f, 24000.0f, 200.0f), "and stay with that decision");
	Check(w.Update(111, 100.0f, 24000.0f, 201.0f), "another flag starts anew");
	Check(w.Update(119, 100.0f, 24000.0f, 10.0f), "clock restart after a map change");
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
	Check(!reg.CanClaimOrKeepSlot(3, 77, 302, 9000.0f, false, false, 1, now),
		"a tank far away does not take the place of an APC at the flag");
	reg.Clear();
	reg.Claim(3, 77, 303, -350.0f, -11650.0f, -6280.0f, 15000.0f, false, false, now);
	reg.Claim(3, 77, 304, -100.0f, -11650.0f, -6280.0f, 12000.0f, false, false, now);
	Check(reg.CanClaimOrKeepSlot(3, 77, 305, 1490.0f, false, true, 2, now),
		"APC next to the open flag does not wait for tanks still crossing the map");

	// Unreachable flag cache (emp_coast bunker) respects 30 s TTL and navEpoch invalidation.
	Check(!reg.IsFlagCachedUnreachable(2, 55, now, 10, 7), "not cached initially");
	reg.MarkFlagUnreachable(2, 55, now, 10, 7, true);
	Check(reg.IsFlagCachedUnreachable(2, 55, now + 15.0f, 10, 8), "no fitting spot counts for the whole team");
	Check(!reg.IsFlagCachedUnreachable(2, 55, now + 15.0f, 11, 7), "invalidated on navEpoch change");
	Check(!reg.IsFlagCachedUnreachable(2, 55, now + 31.0f, 10, 7), "expired after 30 s");

	// A failed route is the problem of the vehicle that searched it until a second one agrees.
	reg.MarkFlagUnreachable(2, 111, now, 10, 301, false);
	reg.MarkFlagUnreachable(2, 111, now + 1.0f, 10, 301, false);
	Check(reg.IsFlagCachedUnreachable(2, 111, now + 2.0f, 10, 301), "wedged vehicle skips the flag");
	Check(!reg.IsFlagCachedUnreachable(2, 111, now + 2.0f, 10, 312), "wedged vehicle does not speak for the team");
	reg.MarkFlagUnreachable(2, 111, now + 3.0f, 10, 312, false);
	Check(reg.IsFlagCachedUnreachable(2, 111, now + 4.0f, 10, 320), "second failing vehicle makes it team-wide");
	reg.MarkFlagUnreachable(2, 111, now + 40.0f, 10, 301, false);
	Check(!reg.IsFlagCachedUnreachable(2, 111, now + 41.0f, 10, 320), "an expired verdict does not count as the second vote");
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

	// On the way across the map the straight-line distance may stand still or grow.
	RuntimeState far;
	far.ResetForFlag(111, 10.0f);
	far.activeInZoneGoal = true;
	far.spotX = -10943.0f;
	far.spotY = 11630.0f;
	for (float t = 10.0f; t <= 70.0f; t += 5.0f)
		Check(far.TickProgress(t, 23000.0f + t * 10.0f, false) == 0, "a long detour is no stall at the flag");
	Check(far.TickProgress(75.0f, 2000.0f, false) == 0 && far.TickProgress(94.0f, 1990.0f, false) == 1,
		"the watch starts on the last leg");
}
} // namespace

int main()
{
	TestEffectivePlayersRequired();
	TestDesiredVehicleCapturers();
	TestEligibilityAndAntiRunaway();
	TestCombatWeaveSuppression();
	TestCandidatePointsInsideBrush();
	TestSecondHeavyFitsWhereverTheFirstStands();
	TestFlagDefenceChoice();
	TestSlotRegistryQuotaHysteresisAndCache();
	TestFootFirst();
	TestRuntimeStallEscalation();

	if (g_failures > 0)
	{
		std::fprintf(stderr, "vehicle_flag_capture_test: %d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("vehicle_flag_capture_test: PASS\n");
	return 0;
}
