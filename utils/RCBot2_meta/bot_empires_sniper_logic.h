#ifndef __BOT_EMPIRES_SNIPER_LOGIC_H__
#define __BOT_EMPIRES_SNIPER_LOGIC_H__

// Pure, SDK-free decision contract for Empires scout sniper scope timing (TODO 19).
// Encapsulates the verified server_srv.so rules from CEmpWeaponBase::ItemPostFrame (0x3bc7a0),
// CWeaponIMPRifle3::ItemPostFrame (0x3c31a0), and CWeaponNFScoutRifle::ItemPostFrame (0x3dd480):
//  - Only toggle scope when the scoped rifle is the active weapon.
//  - Never tap IN_ATTACK2 or burn toggleFails while reloading, deploying (player m_flNextAttack),
//    bolt-cycling (weapon m_flNextPrimaryAttack/m_flNextSecondaryAttack), or sprinting (which
//    pushes m_flNextSecondaryAttack forward and cancels iron sights in CEmpWeaponBase::ItemPostFrame).
//  - Never fall through to fire unscoped while a scope toggle is still in flight (settleUntil < toggleAt).

namespace EmpiresSniperLogic
{
constexpr float kScopeEnterDist = 750.0f;
constexpr float kScopeKeepDist = 600.0f;
constexpr int kMaxToggleFails = 3;
constexpr float kToggleRetryInterval = 0.6f;
constexpr float kToggleFailResetCooldown = 10.0f;
constexpr float kActiveAimWindow = 1.0f;

enum class Action
{
	SelectWeapon,
	WaitWeaponBusy,
	TapToggleScope,
	WaitScopeSettle,
	ReadyToFire
};

struct ScopeInput
{
	float now = 0.0f;
	float curTime = 0.0f;
	float dist = 0.0f;
	bool weaponActive = true;
	bool stateKnown = false;
	bool scoped = false;
	bool inReload = false;
	bool sprinting = false;
	float playerNextAttack = 0.0f;
	float weaponNextPrimary = 0.0f;
	float weaponNextSecondary = 0.0f;
	float settleUntil = 0.0f;
	float nextShot = 0.0f;
	float toggleAt = 0.0f;
	float toggleFailResetAt = 0.0f;
	int toggleFails = 0;
	bool toggleExpect = false;
};

struct ScopeDecision
{
	Action action = Action::ReadyToFire;
	bool wantScope = false;
	bool duck = false;
	bool cancelSprint = false;
	int nextToggleFails = 0;
	bool nextToggleExpect = false;
	float nextToggleAt = 0.0f;
	float nextToggleFailResetAt = 0.0f;
};

inline bool WantScopeForDistance(const bool currentlyScoped, const float dist)
{
	return currentlyScoped ? (dist >= kScopeKeepDist) : (dist >= kScopeEnterDist);
}

inline ScopeDecision EvaluateScope(const ScopeInput& in)
{
	ScopeDecision out;
	out.wantScope = WantScopeForDistance(in.scoped, in.dist);
	out.duck = out.wantScope;
	out.cancelSprint = out.wantScope || in.scoped;
	out.nextToggleFails = in.toggleFails;
	out.nextToggleExpect = in.toggleExpect;
	out.nextToggleAt = in.toggleAt;
	out.nextToggleFailResetAt = in.toggleFailResetAt;

	// Never tap IN_ATTACK2 while holding a different weapon (e.g. pistol/binoculars/grenade).
	if (!in.weaponActive)
	{
		out.action = Action::SelectWeapon;
		out.nextToggleAt = 0.0f;
		return out;
	}

	if (in.stateKnown && out.wantScope == in.scoped)
	{
		out.nextToggleFails = 0;
		out.nextToggleAt = 0.0f;
	}
	else if (out.nextToggleFails >= kMaxToggleFails && in.now >= in.toggleFailResetAt)
	{
		out.nextToggleFails = 0;
		out.nextToggleAt = 0.0f;
	}

	if (in.stateKnown && out.wantScope != in.scoped && out.nextToggleFails < kMaxToggleFails)
	{
		const bool weaponBusy = in.inReload ||
			(in.curTime > 0.0f && (in.curTime < in.playerNextAttack ||
				in.curTime < in.weaponNextSecondary ||
				in.curTime < in.weaponNextPrimary)) ||
			(out.wantScope && in.sprinting);
		if (weaponBusy)
		{
			out.action = Action::WaitWeaponBusy;
			return out;
		}
		// Keep waiting while a previous IN_ATTACK2 tap is still within its response window;
		// never fall through to fire unscoped even if settleUntil < toggleAt.
		if (in.now < out.nextToggleAt)
		{
			out.action = Action::WaitScopeSettle;
			return out;
		}
		if (out.nextToggleAt > 0.0f && in.toggleExpect == out.wantScope)
		{
			++out.nextToggleFails;
			if (out.nextToggleFails >= kMaxToggleFails)
				out.nextToggleFailResetAt = in.now + kToggleFailResetCooldown;
		}
		if (out.nextToggleFails < kMaxToggleFails)
		{
			out.nextToggleExpect = out.wantScope;
			out.nextToggleAt = in.now + kToggleRetryInterval;
			out.action = Action::TapToggleScope;
			return out;
		}
	}

	if (in.now < in.settleUntil || in.now < in.nextShot)
	{
		out.action = Action::WaitScopeSettle;
		return out;
	}

	out.action = Action::ReadyToFire;
	return out;
}

// Guard for tickEmpiresZoomSafety(): walking along a navmesh path while actively engaging a
// visible distant target must NOT unscope the sniper between modThink() and handleWeapons().
inline bool ShouldSafetyUnscope(const bool nonCombatTask, const bool lookIsWaypoint,
	const bool seeEnemy, const float enemyDist, const float now, const float lastAim)
{
	if (nonCombatTask)
		return true;
	const bool activeEngage = seeEnemy && enemyDist >= kScopeKeepDist &&
		lastAim > 0.0f && (now - lastAim) < kActiveAimWindow;
	if (lookIsWaypoint && !activeEngage)
		return true;
	if (!seeEnemy)
		return lastAim <= 0.0f || (now - lastAim) >= kActiveAimWindow;
	return enemyDist < kScopeKeepDist;
}

} // namespace EmpiresSniperLogic

#endif // __BOT_EMPIRES_SNIPER_LOGIC_H__

