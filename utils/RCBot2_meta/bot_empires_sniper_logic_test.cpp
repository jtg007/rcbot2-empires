#include "bot_empires_sniper_logic.h"

#include <cstdio>
#include <cstdlib>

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
} // namespace

int main()
{
	using namespace EmpiresSniperLogic;

	// SNIPER-1: Wrong active weapon -> select sniper first without tapping or burning toggleFails.
	{
		ScopeInput in;
		in.now = 10.0f;
		in.curTime = 10.0f;
		in.dist = 1800.0f;
		in.weaponActive = false;
		in.stateKnown = true;
		in.scoped = false;
		in.toggleAt = 9.5f;
		const ScopeDecision d = EvaluateScope(in);
		Expect(d.action == Action::SelectWeapon, "SNIPER-1: non-active weapon must select sniper first");
		Expect(d.nextToggleFails == 0, "SNIPER-1: must not burn toggleFails while switching weapon");
		Expect(d.nextToggleAt == 0.0f, "SNIPER-1: clears stale toggleAt during weapon switch");
		Expect(d.cancelSprint, "SNIPER-1: cancels sprint when preparing long-range scope");
	}

	// SNIPER-2: Weapon deploying (playerNextAttack), reloading, bolt-cycling, or sprinting -> WaitWeaponBusy, 0 toggleFails.
	{
		ScopeInput base;
		base.now = 20.0f;
		base.curTime = 20.0f;
		base.dist = 2000.0f;
		base.weaponActive = true;
		base.stateKnown = true;
		base.scoped = false;
		base.toggleAt = 19.0f;
		base.toggleExpect = true;

		ScopeInput deploying = base;
		deploying.playerNextAttack = 20.4f;
		const ScopeDecision dDeploy = EvaluateScope(deploying);
		Expect(dDeploy.action == Action::WaitWeaponBusy && dDeploy.nextToggleFails == 0,
			"SNIPER-2a: wait during playerNextAttack weapon deploy without burning toggleFails");

		ScopeInput reloading = base;
		reloading.inReload = true;
		const ScopeDecision dReload = EvaluateScope(reloading);
		Expect(dReload.action == Action::WaitWeaponBusy && dReload.nextToggleFails == 0,
			"SNIPER-2b: wait during m_bInReload without burning toggleFails");

		ScopeInput cycling = base;
		cycling.weaponNextSecondary = 20.8f;
		const ScopeDecision dCycle = EvaluateScope(cycling);
		Expect(dCycle.action == Action::WaitWeaponBusy && dCycle.nextToggleFails == 0,
			"SNIPER-2c: wait during bolt cycle without burning toggleFails");

		ScopeInput sprinting = base;
		sprinting.sprinting = true;
		const ScopeDecision dSprint = EvaluateScope(sprinting);
		Expect(dSprint.action == Action::WaitWeaponBusy && dSprint.cancelSprint && dSprint.nextToggleFails == 0,
			"SNIPER-2d: cancel sprint and wait before tapping scope");
	}

	// SNIPER-3: Timer inversion guard (settleUntil < toggleAt) must NEVER fire unscoped while toggle is pending.
	{
		ScopeInput in;
		in.now = 30.52f;
		in.curTime = 30.52f;
		in.dist = 1514.0f;
		in.weaponActive = true;
		in.stateKnown = true;
		in.scoped = false;
		in.toggleAt = 30.60f;
		in.toggleExpect = true;
		in.settleUntil = 30.51f; // elapsed before toggleAt!
		in.nextShot = 0.0f;
		const ScopeDecision d = EvaluateScope(in);
		Expect(d.action == Action::WaitScopeSettle,
			"SNIPER-3: must hold fire while scope toggle is still pending even if settleUntil elapsed");
		Expect(d.nextToggleFails == 0, "SNIPER-3: must not count fail before toggleAt expires");
	}

	// SNIPER-4: Normal scope-in -> settle -> fire scoped.
	{
		ScopeInput in;
		in.now = 40.0f;
		in.curTime = 40.0f;
		in.dist = 2144.0f;
		in.weaponActive = true;
		in.stateKnown = true;
		in.scoped = false;
		in.settleUntil = 40.7f;
		const ScopeDecision d1 = EvaluateScope(in);
		Expect(d1.action == Action::TapToggleScope && d1.nextToggleFails == 0 && d1.nextToggleExpect,
			"SNIPER-4a: fresh distant target taps IN_ATTACK2 to scope");

		in.now = 40.1f;
		in.curTime = 40.1f;
		in.scoped = true;
		in.toggleAt = d1.nextToggleAt;
		in.toggleExpect = d1.nextToggleExpect;
		const ScopeDecision d2 = EvaluateScope(in);
		Expect(d2.action == Action::WaitScopeSettle && d2.nextToggleFails == 0 && d2.nextToggleAt == 0.0f,
			"SNIPER-4b: once scoped, clears toggleAt and waits for aim settle");

		in.now = 40.8f;
		in.curTime = 40.8f;
		in.toggleAt = d2.nextToggleAt;
		const ScopeDecision d3 = EvaluateScope(in);
		Expect(d3.action == Action::ReadyToFire && d3.wantScope && d3.duck,
			"SNIPER-4c: after settle elapses while scoped, fires cleanly");
	}

	// SNIPER-5: Genuine repeated toggle failures exhaust at 3, set 10s reset, and allow fallback fire rather than freezing.
	{
		ScopeInput in;
		in.now = 50.0f;
		in.curTime = 50.0f;
		in.dist = 2100.0f;
		in.weaponActive = true;
		in.stateKnown = true;
		in.scoped = false;
		in.toggleExpect = true;
		in.toggleAt = 49.0f;
		in.toggleFails = 2;
		in.settleUntil = 49.0f;
		const ScopeDecision d = EvaluateScope(in);
		Expect(d.action == Action::ReadyToFire && d.nextToggleFails == 3 &&
			d.nextToggleFailResetAt > 59.0f,
			"SNIPER-5: third confirmed failure sets cooldown and falls back to firing");
	}

	// SNIPER-6: Safety unscope must NOT fight an actively aiming sniper walking along a navmesh path.
	{
		Expect(!ShouldSafetyUnscope(false, true, true, 2144.0f, 100.2f, 100.0f),
			"SNIPER-6a: LOOK_WAYPOINT with visible distant enemy & recent aim must NOT unscope");
		Expect(ShouldSafetyUnscope(false, true, false, 0.0f, 100.2f, 100.0f),
			"SNIPER-6b: LOOK_WAYPOINT without visible enemy must unscope");
		Expect(ShouldSafetyUnscope(true, false, true, 2144.0f, 100.2f, 100.0f),
			"SNIPER-6c: non-combat task (build/revive/vehicle) must always unscope");
		Expect(ShouldSafetyUnscope(false, false, true, 450.0f, 100.2f, 100.0f),
			"SNIPER-6d: enemy closer than 600 HU must unscope");
		Expect(ShouldSafetyUnscope(false, false, false, 0.0f, 101.5f, 100.0f),
			"SNIPER-6e: enemy lost for >= 1.0 s must unscope");
	}

	if (g_failures != 0)
	{
		std::fprintf(stderr, "bot_empires_sniper_logic_test: %d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("bot_empires_sniper_logic_test: PASS (6/6)\n");
	return 0;
}

