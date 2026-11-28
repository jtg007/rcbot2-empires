// Combat v2, wave 1 (rcbot_empires_combat_v2): SDK-free helpers for target choice,
// the corner-trace cache and the aim error (steady aim for the guided RPG). Unit test:
// scripts/run_combat_aim_tests.sh (bot_empires_combat_aim_test.cpp).
//
// Modes: 0 = off (legacy), 1 = target fix + corner cache, 2 = aim error + steady RPG aim, 3 = all.
#ifndef BOT_EMPIRES_COMBAT_AIM_H
#define BOT_EMPIRES_COMBAT_AIM_H

#include <algorithm>
#include <cmath>

namespace EmpiresCombatAim
{

inline bool TargetFixEnabled(int mode) { return mode == 1 || mode == 3; }
inline bool CornerCacheEnabled(int mode) { return mode == 1 || mode == 3; }
inline bool AimErrorEnabled(int mode) { return mode == 2 || mode == 3; }

struct Vec3
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

inline float Dist(const Vec3& a, const Vec3& b)
{
	const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
	return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// -----------------------------------------------------------------------------
// 1. Target choice: a hidden current target must not outrank a visible enemy.
// -----------------------------------------------------------------------------
// CBot::findEnemy seeds CFindEnemyFunc with the current target even when it is
// hidden (setOldEnemy), then only visible enemies compete with a strictly lower
// factor. CBotEmpires::getEnemyFactor gave the current target -target_keep, so a
// hidden target 1000 away (factor 400) kept the bot off a visible, quiet enemy
// at 500. With the fix the keep bonus counts only while the target is visible:
// a hidden current target competes with its plain factor, so a visible enemy wins
// when it is really better (closer, firing), and the bot does not flip back and
// forth between two far enemies that hide in turn (first version: +100000 for a
// hidden target, Palmbay A/B 20261128-135806: 154 of 419 switches were A->B->A,
// median distance 5900-7300). With no other enemy visible the hidden target stays
// (last-known hold and search unchanged).
inline float CurrentTargetAdjust(bool isCurrentTarget, bool currentlyVisible, float keepBonus, bool fix)
{
	if (!isCurrentTarget)
		return 0.0f;
	if (fix && !currentlyVisible)
		return 0.0f;
	return -(std::max)(0.0f, keepBonus);
}

struct TargetCandidate
{
	float factor = 0.0f; // getEnemyFactor() including CurrentTargetAdjust()
	bool visible = false;
};

// Mirrors CBot::findEnemy + CFindEnemyFunc: the current target (index `current`,
// -1 for none) is the seed even when hidden; visible candidates replace the best
// only with a strictly lower factor. Returns the chosen index or -1.
inline int SelectTarget(const TargetCandidate* candidates, int count, int current)
{
	int best = -1;
	float bestFactor = 0.0f;
	if (current >= 0 && current < count)
	{
		best = current;
		bestFactor = candidates[current].factor;
	}
	for (int i = 0; i < count; ++i)
	{
		if (!candidates[i].visible)
			continue;
		if (best < 0 || candidates[i].factor < bestFactor)
		{
			best = i;
			bestFactor = candidates[i].factor;
		}
	}
	return best;
}

// -----------------------------------------------------------------------------
// 4. Corner-trace cache for BendLineOfSightToCorner (up to ~129 traces a call,
//    called every frame while a lost corner is held).
// -----------------------------------------------------------------------------
constexpr float kCornerCacheSeconds = 0.2f;
constexpr float kCornerCacheMaxEyeMove = 32.0f;    // bot moved more -> trace again
constexpr float kCornerCacheMaxTargetMove = 16.0f; // other spot / corner -> trace again

struct CornerCache
{
	bool valid = false;
	float time = 0.0f;
	Vec3 eye;
	Vec3 target;
	bool found = false;
	Vec3 result;
	int hits = 0;
	int misses = 0;
};

inline bool CornerCacheLookup(CornerCache& cache, float now, const Vec3& eye, const Vec3& target,
	bool& found, Vec3& result)
{
	if (!cache.valid || now < cache.time || now - cache.time > kCornerCacheSeconds ||
		Dist(cache.eye, eye) > kCornerCacheMaxEyeMove || Dist(cache.target, target) > kCornerCacheMaxTargetMove)
	{
		cache.valid = false;
		++cache.misses;
		return false;
	}
	found = cache.found;
	result = cache.result;
	++cache.hits;
	return true;
}

inline void CornerCacheStore(CornerCache& cache, float now, const Vec3& eye, const Vec3& target, bool found,
	const Vec3& result)
{
	cache.valid = true;
	cache.time = now;
	cache.eye = eye;
	cache.target = target;
	cache.found = found;
	cache.result = result;
}

// -----------------------------------------------------------------------------
// 3. Aim error: bell-shaped noise, a small base error that settles on a target,
//    movement error scaled as before (CBot::modAim), steady aim for the guided RPG.
// -----------------------------------------------------------------------------
// Mean of three uniform values in [-1, 1]: bell shaped, bounded to [-1, 1], std 1/3.
inline float BellNoise(float u1, float u2, float u3)
{
	return (u1 + u2 + u3) / 3.0f;
}
// Scale so the bell's spread matches the old uniform term (std 0.567 vs 0.577); tails stay
// bounded at 1.7 instead of a flat box.
constexpr float kBellScale = 1.7f;

constexpr float kSettleSeconds = 0.8f;  // aim settles on a new target within this
constexpr float kSettleFloor = 0.35f;   // remaining share of the base error once settled
constexpr float kBaseErrorDegPerUnskill = 3.0f; // aim skill 0.8 -> 0.6 deg fresh
constexpr float kBaseErrorMinDeg = 0.15f;       // even a perfect skill profile keeps a little
constexpr float kScopedSteadyScale = 0.25f;     // settled scoped sniper
constexpr float kMaxBaseErrorHU = 40.0f;
constexpr float kBaseErrorResampleSeconds = 0.3f; // slow drift, not per-update jitter

inline float SettleFactor(float timeOnTarget)
{
	if (!(timeOnTarget > 0.0f))
		return 1.0f;
	if (timeOnTarget >= kSettleSeconds)
		return kSettleFloor;
	return 1.0f - (1.0f - kSettleFloor) * (timeOnTarget / kSettleSeconds);
}

inline float BaseErrorDegrees(float aimSkill, float settle, bool scopedSteady)
{
	const float skill = (std::min)(1.0f, (std::max)(0.0f, aimSkill));
	float deg = (kBaseErrorDegPerUnskill * (1.0f - skill) + kBaseErrorMinDeg) * settle;
	if (scopedSteady)
		deg *= kScopedSteadyScale;
	return deg;
}

// Linear radius of an angular error at a distance, capped.
inline float BaseErrorLinear(float degrees, float distance)
{
	if (!(distance > 0.0f) || !(degrees > 0.0f))
		return 0.0f;
	return (std::min)(kMaxBaseErrorHU, std::tan(degrees * 3.14159265f / 180.0f) * distance);
}

// Movement term of CBot::modAim with bell noise instead of randomFloat(-vel, vel).
inline float MovementError(float bell, float relVelScaled, float distFactor, float halfSize)
{
	return bell * kBellScale * std::fabs(relVelScaled) * distFactor * halfSize;
}

// Infantry RPG (weapon ids 13/27): no lead. The rocket is player-guided: every tick it steers
// toward a point on the shooter's eye ray (CEmpBaseMissile::SeekThink guidance mode 3, 2000 u/s,
// reverse-engineering/notes/rpg-rocket.md). A lead held on the view would steer it ahead of the
// target. The best aim is a steady view on the target until impact: no movement jitter and no
// drifting base error while a guided rocket is the weapon.
inline float AimErrorScale(bool guidedRocket)
{
	return guidedRocket ? 0.0f : 1.0f;
}

} // namespace EmpiresCombatAim

#endif // BOT_EMPIRES_COMBAT_AIM_H
