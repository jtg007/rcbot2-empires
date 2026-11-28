#include "bot_empires_combat_aim.h"

#include <cmath>
#include <cstdio>
#include <random>

using namespace EmpiresCombatAim;

namespace
{
int g_failures = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

constexpr float kKeep = 600.0f; // rcbot_empires_target_keep default

// CBotEmpires::getEnemyFactor for a bot player that is not a scout: distance, -512 while
// firing, plus the current-target adjustment under test.
float Factor(float distance, bool firing, bool current, bool visible, bool fix)
{
	return distance - (firing ? 512.0f : 0.0f) + CurrentTargetAdjust(current, visible, kKeep, fix);
}

void TestHiddenTargetBlocksVisibleEnemy()
{
	// 2 vs 1: old target hidden at 1000, new enemy visible at 500, not firing yet.
	for (const bool fix : { false, true })
	{
		TargetCandidate c[2];
		c[0] = { Factor(1000.0f, false, true, false, fix), false };
		c[1] = { Factor(500.0f, false, false, true, fix), true };
		const int chosen = SelectTarget(c, 2, 0);
		if (!fix)
			Expect(chosen == 0, "legacy: hidden target (1000-600=400) blocks visible enemy at 500 (bug reproduced)");
		else
			Expect(chosen == 1, "fix: visible enemy at 500 wins over hidden current target");
	}
	// Legacy needed the visible enemy > 600 closer, or firing.
	{
		TargetCandidate c[2];
		c[0] = { Factor(1000.0f, false, true, false, false), false };
		c[1] = { Factor(500.0f, true, false, true, false), true };
		Expect(SelectTarget(c, 2, 0) == 1, "legacy: a firing visible enemy (-512) already won");
	}
}

void TestHiddenTargetNoPingPong()
{
	// A hidden current target competes with its plain distance: a farther visible quiet enemy does
	// not take over, a closer one does.
	TargetCandidate c[2];
	c[0] = { Factor(400.0f, false, true, false, true), false };
	c[1] = { Factor(900.0f, false, false, true, true), true };
	Expect(SelectTarget(c, 2, 0) == 0, "fix: hidden near target kept against a farther quiet visible enemy");
	c[1] = { Factor(900.0f, true, false, true, true), true };
	Expect(SelectTarget(c, 2, 0) == 1, "fix: a firing visible enemy (-512) wins over the hidden near target");
	// Two far enemies A (5900) and B (7300) hiding in turn: at most one switch, never back.
	int current = 0; // A, B visible, A hidden
	int switches = 0;
	for (int round = 0; round < 6; ++round)
	{
		const bool aVisible = (round % 2) == 1;
		TargetCandidate t[2];
		t[0] = { Factor(5900.0f, false, current == 0, aVisible, true), aVisible };
		t[1] = { Factor(7300.0f, false, current == 1, !aVisible, true), !aVisible };
		const int chosen = SelectTarget(t, 2, current);
		if (chosen != current)
			++switches;
		current = chosen;
	}
	Expect(switches <= 1, "fix: no ping-pong between two far enemies hiding in turn");
}

void TestTwoVisibleEnemiesKeepHysteresis()
{
	for (const bool fix : { false, true })
	{
		// Current visible at 1000 (400), other visible at 500: keep (needs > 600 better).
		TargetCandidate c[2];
		c[0] = { Factor(1000.0f, false, true, true, fix), true };
		c[1] = { Factor(500.0f, false, false, true, fix), true };
		Expect(SelectTarget(c, 2, 0) == 0, "two visible: current target kept inside 600 (hysteresis)");
		// Other visible at 350 (better by 650): switch.
		c[1] = { Factor(350.0f, false, false, true, fix), true };
		Expect(SelectTarget(c, 2, 0) == 1, "two visible: switch when clearly better (> 600)");
		// Exactly 600 better: no switch (strictly lower factor needed).
		c[1] = { Factor(400.0f, false, false, true, fix), true };
		Expect(SelectTarget(c, 2, 0) == 0, "two visible: equal factor keeps current");
	}
}

void TestHiddenTargetKeptWhenAloneAndNoTarget()
{
	for (const bool fix : { false, true })
	{
		// Only the hidden current target, another enemy hidden too: the hidden target stays
		// (last-known hold 2.5 s and the last-known search keep working).
		TargetCandidate c[2];
		c[0] = { Factor(800.0f, false, true, false, fix), false };
		c[1] = { Factor(300.0f, false, false, false, fix), false };
		Expect(SelectTarget(c, 2, 0) == 0, "hidden current target stays when no enemy is visible");
		// No current target: nearest visible.
		c[0] = { Factor(800.0f, false, false, true, fix), true };
		c[1] = { Factor(300.0f, false, false, true, fix), true };
		Expect(SelectTarget(c, 2, -1) == 1, "no current target: nearest visible enemy");
		Expect(SelectTarget(c, 0, -1) == -1, "nothing: no target");
	}
	Expect(CurrentTargetAdjust(false, false, kKeep, true) == 0.0f, "non-current target untouched");
	Expect(CurrentTargetAdjust(true, true, -5.0f, true) == 0.0f, "negative keep clamps to 0");
}

void TestCornerCache()
{
	CornerCache cache;
	bool found = false;
	Vec3 result;
	const Vec3 eye{ 0, 0, 64 }, target{ 500, 0, 48 }, corner{ 100, 50, 64 };
	Expect(!CornerCacheLookup(cache, 1.0f, eye, target, found, result), "empty cache misses");
	CornerCacheStore(cache, 1.0f, eye, target, true, corner);
	Expect(CornerCacheLookup(cache, 1.15f, Vec3{ 10, 0, 64 }, target, found, result) && found &&
		result.x == 100.0f && result.y == 50.0f, "hit within 0.2 s and 10 HU");
	Expect(!CornerCacheLookup(cache, 1.25f, eye, target, found, result), "older than 0.2 s misses");
	CornerCacheStore(cache, 2.0f, eye, target, false, corner);
	Expect(CornerCacheLookup(cache, 2.1f, eye, target, found, result) && !found, "cached failure is a hit too");
	Expect(!CornerCacheLookup(cache, 2.1f, Vec3{ 40, 0, 64 }, target, found, result), "bot moved > 32 HU misses");
	CornerCacheStore(cache, 3.0f, eye, target, true, corner);
	Expect(!CornerCacheLookup(cache, 3.05f, eye, Vec3{ 520, 0, 48 }, found, result), "target moved > 16 HU misses");
	CornerCacheStore(cache, 4.0f, eye, target, true, corner);
	Expect(!CornerCacheLookup(cache, 0.5f, eye, target, found, result), "time went back (map change) misses");
	Expect(cache.hits == 2 && cache.misses == 5, "hit/miss counters");
}

void TestBellNoise()
{
	std::mt19937 rng(12345);
	std::uniform_real_distribution<float> u(-1.0f, 1.0f);
	const int n = 200000;
	double sum = 0.0, sq = 0.0;
	int inner = 0, outer = 0;
	float maxAbs = 0.0f;
	for (int i = 0; i < n; ++i)
	{
		const float b = BellNoise(u(rng), u(rng), u(rng)) * kBellScale;
		sum += b;
		sq += static_cast<double>(b) * b;
		maxAbs = (std::max)(maxAbs, std::fabs(b));
		if (std::fabs(b) < 0.567f)
			++inner;
		if (std::fabs(b) > 1.2f)
			++outer;
	}
	const double mean = sum / n;
	const double sd = std::sqrt(sq / n - mean * mean);
	Expect(std::fabs(mean) < 0.01, "bell noise is centred");
	Expect(sd > 0.53 && sd < 0.60, "bell spread matches the old uniform term (std ~0.567)");
	Expect(maxAbs <= kBellScale + 1e-4f, "bell noise bounded");
	// A flat box with the same std has 57.7 % inside 1 std and 0 % beyond 1.2 of 1.0 range... the
	// bell keeps more hits near the centre than a box of the same spread.
	Expect(static_cast<double>(inner) / n > 0.64, "bell: more shots near the centre than a flat box (57.7 %)");
	Expect(static_cast<double>(outer) / n < 0.05, "bell: few wide outliers");
}

void TestBaseErrorAndSettling()
{
	Expect(SettleFactor(0.0f) == 1.0f, "fresh target: full base error");
	Expect(SettleFactor(0.4f) < 1.0f && SettleFactor(0.4f) > kSettleFloor, "settling in between");
	Expect(SettleFactor(2.0f) == kSettleFloor, "settled floor");
	const float fresh = BaseErrorDegrees(0.8f, SettleFactor(0.0f), false);
	const float settled = BaseErrorDegrees(0.8f, SettleFactor(1.0f), false);
	const float scoped = BaseErrorDegrees(0.8f, SettleFactor(1.0f), true);
	Expect(fresh > 0.5f && fresh < 1.0f, "skill 0.8 fresh base error ~0.75 deg");
	Expect(settled < fresh * 0.5f && settled > 0.0f, "settled error smaller but not zero (no laser)");
	Expect(scoped < settled * 0.3f && scoped > 0.0f, "scoped steady sniper nearly exact");
	Expect(BaseErrorDegrees(1.0f, 1.0f, false) >= kBaseErrorMinDeg - 1e-5f, "perfect skill keeps a minimum");
	// Standing target, standing bot, 1000 HU: old code had 0 lateral error.
	const float atRange = BaseErrorLinear(settled, 1000.0f);
	Expect(atRange > 2.0f && atRange < 8.0f, "settled error at 1000 HU a few units (inside the 16 HU half width)");
	Expect(BaseErrorLinear(fresh, 100000.0f) == kMaxBaseErrorHU, "base error capped");
	Expect(BaseErrorLinear(fresh, 0.0f) == 0.0f, "no error at zero distance");
	// Movement still scales like before: twice the relative speed, twice the error.
	Expect(std::fabs(MovementError(0.5f, 2.0f, 0.3f, 16.0f) - 2.0f * MovementError(0.5f, 1.0f, 0.3f, 16.0f)) < 1e-4f,
		"movement error proportional to relative velocity");
	Expect(MovementError(0.5f, 0.0f, 0.3f, 16.0f) == 0.0f, "no movement, no movement error");
}

void TestGuidedRocketSteadyAim()
{
	Expect(AimErrorScale(true) == 0.0f, "guided RPG: no aim error (the view steers the rocket)");
	Expect(AimErrorScale(false) == 1.0f, "other weapons: full aim error");
}

void TestModes()
{
	Expect(!TargetFixEnabled(0) && !CornerCacheEnabled(0) && !AimErrorEnabled(0), "mode 0 off");
	Expect(TargetFixEnabled(1) && CornerCacheEnabled(1) && !AimErrorEnabled(1), "mode 1 target+cache");
	Expect(!TargetFixEnabled(2) && !CornerCacheEnabled(2) && AimErrorEnabled(2), "mode 2 aim");
	Expect(TargetFixEnabled(3) && CornerCacheEnabled(3) && AimErrorEnabled(3), "mode 3 all");
}
} // namespace

int main()
{
	TestHiddenTargetBlocksVisibleEnemy();
	TestHiddenTargetNoPingPong();
	TestTwoVisibleEnemiesKeepHysteresis();
	TestHiddenTargetKeptWhenAloneAndNoTarget();
	TestCornerCache();
	TestBellNoise();
	TestBaseErrorAndSettling();
	TestGuidedRocketSteadyAim();
	TestModes();
	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d combat aim test(s) failed\n", g_failures);
		return 1;
	}
	std::printf("combat aim tests passed\n");
	return 0;
}
