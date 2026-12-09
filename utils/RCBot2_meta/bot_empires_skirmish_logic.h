// Pure-C++ infantry skirmish range bands, crouch cadence, navmesh hurt-cover lifecycle,
// and cover fire-permission rules (TODO 3.25).
// SDK-free so it can be unit-tested offline (scripts/run_skirmish_logic_tests.sh).
#ifndef BOT_EMPIRES_SKIRMISH_LOGIC_H
#define BOT_EMPIRES_SKIRMISH_LOGIC_H

#include "bot_empires_action_owner.h"

#include <algorithm>

namespace EmpiresSkirmishLogic
{
// Empires class IDs (matching EMP_CLASS_* in bot_empires.h).
constexpr int kClassScout = 0;
constexpr int kClassRifleman = 1;
constexpr int kClassGrenadier = 2;
constexpr int kClassEngineer = 3;

// Skirmish crouch thresholds.
constexpr float kCrouchRange = 500.0f;      // never stop/crouch inside close quarters
constexpr float kLongCrouchRange = 700.0f;  // higher burst-crouch chance for long-range weapons
constexpr float kMaxLeaveDist = 2000.0f;    // cap skirmish hysteresis to avoid long-range standoffs

// Navmesh hurt-cover timings (replaces legacy 4-7 s CGotoHideSpotSched + 12 s cap so
// Tier 1/2 priority orders are not stalled).
constexpr float kHurtCoverWaitMin = 2.0f;
constexpr float kHurtCoverWaitMax = 3.5f;
constexpr float kHurtCoverMaxDuration = 6.0f;
constexpr float kSkirmishCoverMaxDuration = 3.5f;

// Scout sticky stun / rifleman sticky on an enemy vehicle, also under a bot order (user 04.12.: "only when
// the opportunity allows"). Inside throw range almost always; walking up to it only with a real chance.
constexpr float kScoutStunThrowDist = 250.0f;
constexpr float kRiflemanStickyThrowDist = 350.0f;
constexpr float kScoutVehicleApproach = 1200.0f;
constexpr float kRiflemanVehicleApproach = 900.0f;
constexpr float kVehicleChaseMaxSpeed = 150.0f;

struct VehicleGrenadeInput
{
	bool scout = false;
	float dist = 0.0f;
	float vehicleSpeed = 0.0f;
	float healthFraction = 1.0f;
	float enemyInfantryDist = -1.0f; // nearest enemy soldier in view, < 0 = none
	bool gunOnBot = false;           // manned and its turret (or hull) points at the bot
	bool allyNear = false;           // a teammate shares the attention
	int othersOnTarget = 0;          // teammates already closing on this vehicle
	bool alreadyStunned = false;
};

// nullptr = go, otherwise the reason against it.
inline const char* VehicleGrenadeBlock(const VehicleGrenadeInput& in)
{
	const float throwDist = in.scout ? kScoutStunThrowDist : kRiflemanStickyThrowDist;
	if (in.dist > (in.scout ? kScoutVehicleApproach : kRiflemanVehicleApproach))
		return "far";
	if (in.scout && in.alreadyStunned)
		return "stunned";
	if (in.enemyInfantryDist >= 0.0f && in.enemyInfantryDist < (in.dist <= throwDist ? 400.0f : 1000.0f))
		return "infantry";
	if (in.dist <= throwDist)
		return nullptr;
	if (in.vehicleSpeed > kVehicleChaseMaxSpeed)
		return "moving";
	if (in.healthFraction < 0.5f)
		return "hurt";
	if (in.othersOnTarget >= 2)
		return "crowded";
	if (in.gunOnBot && !in.allyNear && in.dist > throwDist + 200.0f)
		return "gun-on-me";
	return nullptr;
}

// Aligns modThink() enemy-abort with VehicleGrenadeBlock() (TODO 3.22): a rifleman/scout
// actively closing on or throwing a sticky/stun grenade at an enemy vehicle only aborts
// for close enemy infantry (< 400 HU while throwing, < 1000 HU while closing), not a
// distant soldier across the map. Non-vehicle actions (sabotage/seismic) still abort at once.
inline bool ShouldAbortBuildingActionForEnemy(const bool grenadeVehicleActive,
	const bool throwingNow, const float enemyInfantryDist)
{
	if (!grenadeVehicleActive)
		return true;
	return enemyInfantryDist >= 0.0f && enemyInfantryDist < (throwingNow ? 400.0f : 1000.0f);
}

struct SkirmishBandInput
{
	float weaponMaxRange = 0.0f;
	float weaponMinRange = 0.0f;
	bool weaponScoped = false;
	int classId = -1;
	bool enemyInVehicle = false;
	bool grenadierRpgEnabled = true;
	bool hasRocket = false;
	float minDistOverride = 0.0f; // Wave 2: rcbot_empires_skirmish_min_dist (> 0 raises nearDist except shotguns)
};

struct SkirmishBandResult
{
	float nearDist = 180.0f;
	float farDist = 650.0f;
	float crouchChance = 0.20f;
	bool rocketStandoff = false;
};

// Class- and weapon-appropriate engagement band:
//   - Shotgun / close-range (<= 900):  110..380  (closes in aggressively)
//   - SMG / pistol (<= 1800):          180..650  (mid-close mobility)
//   - Rifle / 50cal / HMG (<= 3000):   300..1050 (keeps mid-range discipline)
//   - Sniper (WEAP_FL_SCOPE / min>=350): 550..1600 (real standoff + crouched bursts)
//   - Grenadier RPG vs vehicle:        550..1300
//   - Grenadier on foot:               far capped at 880 (mortar takes >= 900), near >= 400 with RPG
inline SkirmishBandResult ComputeSkirmishBand(const SkirmishBandInput& in)
{
	SkirmishBandResult out;
	const bool rocketStandoff = in.enemyInVehicle && in.classId == kClassGrenadier &&
		in.grenadierRpgEnabled && in.hasRocket;
	if (rocketStandoff)
	{
		out.nearDist = 550.0f;
		out.farDist = 1300.0f;
		out.crouchChance = 0.25f;
		out.rocketStandoff = true;
		return out;
	}

	const float maxRange = in.weaponMaxRange > 0.0f ? in.weaponMaxRange : 1200.0f;
	bool isShotgun = false;
	if (in.weaponScoped || in.weaponMinRange >= 350.0f)
	{
		out.nearDist = 550.0f;
		out.farDist = 1600.0f;
		out.crouchChance = 0.35f;
	}
	else if (maxRange <= 900.0f)
	{
		out.nearDist = 110.0f;
		out.farDist = 380.0f;
		out.crouchChance = 0.10f;
		isShotgun = true;
	}
	else if (maxRange <= 1800.0f)
	{
		out.nearDist = 180.0f;
		out.farDist = 650.0f;
		out.crouchChance = 0.20f;
	}
	else
	{
		out.nearDist = 300.0f;
		out.farDist = 1050.0f;
		out.crouchChance = 0.30f;
	}

	if (in.classId == kClassGrenadier)
	{
		out.farDist = (std::min)(out.farDist, 880.0f);
		if (in.grenadierRpgEnabled && in.hasRocket)
			out.nearDist = (std::max)(out.nearDist, 400.0f);
	}
	if (in.minDistOverride > 0.0f && !isShotgun)
	{
		out.nearDist = (std::max)(out.nearDist, in.minDistOverride);
		out.farDist = (std::max)(out.farDist, out.nearDist + 150.0f);
	}
	return out;
}

// TODO 26 / Wave 2: fights end on distance only after the enemy stays beyond the leave distance
// (+250 HU hysteresis) for 2.5 s, and a new enemy switches the target seamlessly without restarting.
constexpr float kSkirmishFarGrace = 2.5f;
constexpr float kSkirmishFarHysteresisAdd = 250.0f;
constexpr float kContactCoverCooldown = 12.0f;
inline bool ShouldEndSkirmishFar(bool continuity, bool active, float farForSeconds)
{
	if (!continuity || !active)
		return true;
	return farForSeconds >= kSkirmishFarGrace;
}
inline bool ShouldSwitchSkirmishTarget(bool continuity, bool active, bool sameEnemy)
{
	return continuity && active && !sameEnemy;
}

// Hysteresis exit distance for handleEmpiresSkirmish (+250 HU floor above band, bounded so long-range bots never freeze).
inline float ComputeLeaveDist(float farDist, bool skirmishActive, bool scoutFlank, bool engineerRear)
{
	float leave = skirmishActive ? (std::max)(farDist * 1.25f, farDist + kSkirmishFarHysteresisAdd) : farDist;
	leave = (std::min)(leave, kMaxLeaveDist);
	if (scoutFlank)
		leave = (std::max)(leave, 1200.0f);
	if (engineerRear)
		leave = (std::max)(leave, 1600.0f);
	return leave;
}

// Decides whether the bot pauses for a brief crouched burst instead of taking another strafe step.
// Never pauses below kCrouchRange unless blocked-step escalation (stage1Blocked) forced a crouch.
inline bool ShouldCrouchPause(bool stage1Blocked, bool strafing, float dist, int phase,
	float crouchChance, float roll01)
{
	if (stage1Blocked)
		return true;
	if (!strafing || phase != 1 || dist <= kCrouchRange)
		return false;
	const float effectiveChance = dist > kLongCrouchRange ? crouchChance : (std::min)(crouchChance, 0.20f);
	return roll01 >= 0.0f && roll01 < effectiveChance;
}

// Wave 8: Rifleman & LMG/HMG crouch-to-fire rule. In Empires, crouching halves rifle/LMG recoil
// and cone spread; LMGs are nearly unusable standing beyond close quarters.
inline bool ShouldRifleCrouchFire(bool enabled, int classId, bool isLmg, float dist,
	bool stationaryFirePhase, bool retreating)
{
	if (!enabled || retreating)
		return false;
	if (isLmg)
		return dist >= 220.0f;
	if (classId == kClassRifleman)
		return dist >= 420.0f && stationaryFirePhase;
	return false;
}

// Empires hurt-cover trigger (3.25b). The generic CBot::hurt hides only after more than
// MaxHealth x braveness (0.7 -> 70 HP) inside one 0.5 s window, which a bot in Empires hardly ever
// survives: 0 hurt covers in 10-bot matches. Here: >= 35 % of max health within 2 s, then a
// cooldown so continuous fire does not keep the bot hiding instead of shooting back.
constexpr float kHurtWindowSeconds = 2.0f;
constexpr float kHurtWindowShare = 0.35f;
constexpr float kHurtCoverCooldown = 9.0f;

struct HurtWindow
{
	float start = -1.0f;   // first damage of the current window (-1: none)
	float damage = 0.0f;
	float cooldownUntil = 0.0f;
};

// Adds one damage event; true when a hurt cover should start now.
inline bool AddHurtDamage(HurtWindow& w, float now, float damage, float maxHealth)
{
	if (w.start < 0.0f || now - w.start > kHurtWindowSeconds)
	{
		w.start = now;
		w.damage = 0.0f;
	}
	if (damage > 0.0f)
		w.damage += damage;
	if (now < w.cooldownUntil || !(maxHealth > 0.0f))
		return false;
	if (w.damage < kHurtWindowShare * maxHealth)
		return false;
	w.cooldownUntil = now + kHurtCoverCooldown;
	w.start = -1.0f;
	w.damage = 0.0f;
	return true;
}

// 3.25b / Wave 2: Empires sends no player_hurt (not in modevents.res), so CBot::hurt never ran.
// React immediately on ANY real damage tick (>= 1 HP loss) with hurt_look and releasing unprotected
// local build/repair locks; if the shooter is beyond enemy_max_dist, seek cover immediately.
// The 35% HP window (AddHurtDamage) remains responsible for full cover retreat within engagement range.
constexpr int kPolledHurtMinDamage = 1;                 // any real damage tick (>= 1 HP)
constexpr float kPolledHurtAttackerSeenSeconds = 1.5f;  // current enemy counts as attacker only if seen this recently
constexpr float kPolledHurtEngineerInterruptShare = 0.2f; // kept for compatibility; >= 1 HP releases unprotected lock
constexpr float kBuildAssignCoverProtectDist = 450.0f;  // suppress hurt cover only once near/at the build site

// An engineer actively building or already at the site keeps working through fire; on a long open walk
// across the map (canyon 20261128-222418: #8 took 66 dmg on an 18500-HU walk and died without cover),
// taking brief hurt cover keeps the engineer alive to reach the site.
inline bool BuildAssignBlocksHurtCover(int buildStage, bool repairActive, float distToSpot)
{
	if (buildStage <= 0 && !repairActive)
		return false;
	if (buildStage >= 2 || repairActive)
		return true;
	return distToSpot <= kBuildAssignCoverProtectDist;
}

struct PolledHurtInput
{
	bool enabled = true;
	bool alive = true;
	bool inVehicle = false;
	bool worldDamage = false;       // m_DmgOrigin at the world origin: fall, drowning, trigger_hurt
	int lastHealth = 0;             // 0 = no reading from this life yet
	int health = 0;
	int maxHealth = 100;
	float enemySeenAgo = -1.0f;     // seconds since the current enemy was seen, < 0 = no enemy
	bool buildAssigned = false;     // director build assignment (VF, radar, ...) owns the engineer
};

struct PolledHurtDecision
{
	bool fire = false;              // call hurt()
	int damage = 0;
	bool passAttacker = false;      // hand the current enemy to hurt() as attacker, else nullptr
	bool allowCover = false;        // false -> hurt(..., bDontHide = true)
	bool interruptEngineer = false; // allow interruptEmpiresEngineerSupportForCombat / release unprotected lock
	bool setHurtLook = false;       // immediately point hurt_look at shooter vector on any >= 1 HP hit
};

inline PolledHurtDecision DecidePolledHurt(const PolledHurtInput& in)
{
	PolledHurtDecision d;
	if (!in.enabled || !in.alive || in.inVehicle || in.lastHealth <= 0 || in.health <= 0 ||
		in.health >= in.lastHealth)
		return d;
	d.damage = in.lastHealth - in.health;
	if (in.worldDamage || d.damage < kPolledHurtMinDamage)
		return d;
	d.fire = true;
	d.setHurtLook = true;
	d.passAttacker = in.enemySeenAgo >= 0.0f && in.enemySeenAgo <= kPolledHurtAttackerSeenSeconds;
	d.allowCover = !in.buildAssigned;
	// Wave 2: release unprotected local build/repair lock on any real damage tick (>= 1 HP).
	d.interruptEngineer = !in.buildAssigned;
	return d;
}

// Wave 2: if shot by an enemy beyond rcbot_empires_enemy_max_dist (whom the bot cannot target back),
// seek cover immediately instead of ignoring the fire until 35% HP is lost.
inline bool ShouldForceLongRangeHurtCover(bool damageOriginValid, float damageOriginDist, float enemyMaxDist)
{
	return damageOriginValid && enemyMaxDist > 0.0f && damageOriginDist > enemyMaxDist;
}

// User feedback 04.12.: bots hit by an unseen shooter (e.g. sniper/flanker outside view cone)
// previously ignored < 35% HP damage in 2 s and took no cover. Trigger navmesh cover at >= 18% HP
// (still subject to the 9 s hurt-cover cooldown) whenever the shooter is unseen with a valid origin.
constexpr float kUnseenHurtCoverShare = 0.18f;

inline bool AddHurtDamageEx(HurtWindow& w, float now, float damage, float maxHealth,
	bool unseenShooterWithOrigin)
{
	if (w.start < 0.0f || now - w.start > kHurtWindowSeconds)
	{
		w.start = now;
		w.damage = 0.0f;
	}
	if (damage > 0.0f)
		w.damage += damage;
	if (now < w.cooldownUntil || !(maxHealth > 0.0f))
		return false;
	const float share = unseenShooterWithOrigin ? kUnseenHurtCoverShare : kHurtWindowShare;
	if (w.damage < share * maxHealth)
		return false;
	w.cooldownUntil = now + kHurtCoverCooldown;
	w.start = -1.0f;
	w.damage = 0.0f;
	return true;
}

// User feedback 04.12.: an engineer holding the calculator/kit while walking between jobs,
// taking fire, or spotting an enemy switches immediately to an owned firearm.
inline bool ShouldHolsterEngineerKit(bool enabled, bool isEngineer, bool holdingKit,
	bool activeKitWork, bool enemyVisible, bool recentlyHurt)
{
	if (!enabled || !isEngineer || !holdingKit)
		return false;
	return !activeKitWork || enemyVisible || recentlyHurt;
}

// User feedback 04.12.: abort enemy structure/wall deconstruction (calculator rush) when
// taking fire, facing a visible enemy within 1400 HU, or when >= 2 living enemies defend the target.
inline const char* WallDeconstructAbortReason(bool enemyVisible, float enemyDist,
	bool recentlyHurt, int enemiesNearTarget)
{
	if (recentlyHurt)
		return "hurt-under-fire";
	if (enemyVisible && enemyDist <= 1400.0f)
		return "enemy-visible";
	if (enemiesNearTarget >= 2)
		return "enemies-defending";
	return nullptr;
}

// User feedback 04.12.: an engineer repairing a barracks from inside still breaks out to fight
// when badly hurt (< 50 HP) or shot at close range (< 450 HU, enemy inside/at doorway).
inline bool ShouldBreakBarracksRepairUnderFire(int healthNow, bool damageOriginValid, float damageOriginDist)
{
	if (healthNow > 0 && healthNow < 50)
		return true;
	return damageOriginValid && damageOriginDist < 450.0f;
}

enum HurtCoverAction
{
	HURT_COVER_NONE = 0,
	HURT_COVER_USE_NAVMESH,
	HURT_COVER_USE_LEGACY_WAYPOINT
};

// Replaces the legacy CGotoHideSpotSched fallback in CBotEmpires::hurt when a navmesh is loaded.
inline HurtCoverAction DecideHurtCoverAction(bool navmeshHurtCoverCvar, bool navmeshLoaded,
	bool skirmishActive, bool fightCoverCvar, bool damageThresholdExceeded)
{
	if (!damageThresholdExceeded)
		return HURT_COVER_NONE;
	if (skirmishActive && fightCoverCvar)
		return HURT_COVER_NONE; // active skirmish already runs findEmpiresSkirmishCover
	if (navmeshHurtCoverCvar && navmeshLoaded)
		return HURT_COVER_USE_NAVMESH;
	return HURT_COVER_USE_LEGACY_WAYPOINT;
}

// Bounds navmesh hurt-cover duration and releases immediately for higher-priority work.
inline bool ShouldEndHurtCover(float elapsedSeconds, bool routeFinished, float waitElapsedSeconds,
	float waitDurationSeconds, bool hasHigherPriorityJob)
{
	if (hasHigherPriorityJob)
		return true;
	if (elapsedSeconds >= kHurtCoverMaxDuration)
		return true;
	if (routeFinished && waitElapsedSeconds >= waitDurationSeconds)
		return true;
	return false;
}

// Replaces unconditional cover=holding-fire in CBotEmpires::handleWeapons:
// under navmesh hurt-cover, keep firing at a visible enemy unless reloading.
inline bool ShouldHoldFireInCover(bool coverActive, bool navmeshHurtCoverCvar,
	bool enemyVisible, bool reloading)
{
	if (!coverActive)
		return false;
	if (!navmeshHurtCoverCvar)
		return true; // legacy behaviour: always hold fire during SCHED_GOOD_HIDE_SPOT
	if (reloading)
		return true;
	return !enemyVisible;
}

// TODO 18 (cohesive skirmish integration, no competing combat-mode layer):
// 1. Let handleEmpiresSkirmish() pause our own sector move order instead of walking past enemies.
//    Engineers keep building/walking unless directly hit recently or enemy is within 800 HU.
constexpr float kEngineerCombatEngageDist = 800.0f;
constexpr float kSkirmishNoProgressSeconds = 22.0f;
constexpr float kHurtSwitchMinCurrentDist = 1100.0f;
constexpr float kHurtSwitchCloserMargin = 450.0f;

struct OrderPauseInput
{
	bool enabled = true;
	bool orderActive = false;
	bool busyAction = false;
	bool enemyVisible = false;
	bool enemyInVehicle = false;
	bool rocketStandoff = false;
	float enemyDist = 0.0f;
	float leaveDist = 0.0f;
	int classId = -1;
	bool recentlyHurt = false;
	bool humanOrderStrict = false; // Wave 2: strict human Move/Attack/Guard march never pauses for ranged skirmish
};

inline bool ShouldSkirmishPauseOrder(const OrderPauseInput& in)
{
	if (!in.enabled || !in.orderActive || in.busyAction || !in.enemyVisible || in.humanOrderStrict)
		return false;
	if (in.enemyInVehicle && !in.rocketStandoff)
		return false;
	if (in.classId == kClassEngineer && !in.recentlyHurt && in.enemyDist >= kEngineerCombatEngageDist)
		return false;
	return in.enemyDist > 0.0f && in.enemyDist <= in.leaveDist;
}

// 2. When hit from a known damage origin much closer than the locked far enemy (playtest 160813:
//    BE #21 kept target #9 at 2991 HU while NF #10 killed him from 612 HU), break the far lock
//    and turn immediately toward the close shooter.
inline bool ShouldHurtSwitchFarTarget(bool enabled, bool hasCurrentEnemy, bool currentEnemyVisible,
	float currentEnemyDist, bool damageOriginValid, float damageOriginDist)
{
	if (!enabled || !damageOriginValid || !(damageOriginDist > 64.0f))
		return false;
	if (!hasCurrentEnemy || !currentEnemyVisible)
		return true;
	return currentEnemyDist >= kHurtSwitchMinCurrentDist &&
		damageOriginDist + kHurtSwitchCloserMargin < currentEnemyDist;
}

// 3. On initial contact (first skirmish decision), take nearby cover immediately when exposed
//    outside close quarters instead of waiting until 35% HP is lost. Cooldown (~12 s) prevents
//    re-triggering contact cover on every target switch or brief re-engagement.
inline bool ShouldTryInitialContactCover(bool enabled, int steps, int covers,
	float dist, float nearDist, bool rocketStandoff, bool onCooldown = false)
{
	if (!enabled || onCooldown || steps > 0 || covers > 0 || rocketStandoff)
		return false;
	return dist >= nearDist + 80.0f && dist >= 240.0f;
}

inline bool ShouldEscalateSkirmishNoProgress(float elapsedSinceProgress)
{
	return elapsedSinceProgress >= kSkirmishNoProgressSeconds;
}

// TODO 26 (AP 6): Continuous skirmish sight grace so brief 1-2 s corner strafe flickers
// do not prematurely end free skirmishes and trigger stop-and-go restarts.
constexpr float kSkirmishBaseSightGrace = 1.0f;
constexpr float kSkirmishContinuousSightGrace = 2.5f;

inline float SkirmishSightGrace(bool continuity, bool pausedOrder)
{
	return (continuity || pausedOrder) ? kSkirmishContinuousSightGrace : kSkirmishBaseSightGrace;
}

// TODO 3.25 (AP 6): Rifleman HE/explosive grenades against clustered infantry or enemies
// who just ducked behind cover during a skirmish (safe against friendly fire).
constexpr float kInfantryGrenadeMinDist = 340.0f;
constexpr float kInfantryGrenadeMaxDist = 880.0f;
constexpr float kInfantryGrenadeClusterRadius = 260.0f;
constexpr float kInfantryGrenadeAllySafeDist = 240.0f;
constexpr float kInfantryGrenadeCooldown = 12.0f;
constexpr float kInfantryGrenadeMinPitchDeg = -70.0f;
constexpr float kInfantryGrenadeMaxPitchDeg = 45.0f;

// Source VectorAngles returns upward pitches in (270, 360) deg; normalize to [-89, 89]
// via EmpiresActionArbitration::NormalizePitchDeg() before applying the lob clamp.
inline float ClampInfantryGrenadePitchDeg(float rawVectorAnglesPitch)
{
	const float pitch = EmpiresActionArbitration::NormalizePitchDeg(rawVectorAnglesPitch);
	return (std::max)(kInfantryGrenadeMinPitchDeg, (std::min)(kInfantryGrenadeMaxPitchDeg, pitch));
}

struct InfantryGrenadeInput
{
	bool enabled = true;
	bool hasHeGrenade = false;
	int ammo = 0;
	bool onCooldown = false;
	float dist = 0.0f;
	float healthFraction = 1.0f;
	int clusteredEnemies = 0; // enemy infantry within kInfantryGrenadeClusterRadius of target
	bool enemyDuckedInCover = false; // enemy seen recently (0.35..2.2 s) and now occluded
	bool allyTooClose = false; // friendly player within kInfantryGrenadeAllySafeDist of target
};

inline bool ShouldThrowInfantryGrenade(const InfantryGrenadeInput& in)
{
	if (!in.enabled || !in.hasHeGrenade || in.ammo <= 0 || in.onCooldown || in.allyTooClose)
		return false;
	if (in.dist < kInfantryGrenadeMinDist || in.dist > kInfantryGrenadeMaxDist)
		return false;
	if (in.healthFraction < 0.35f)
		return false;
	if (in.clusteredEnemies >= 2)
		return true;
	return in.enemyDuckedInCover && in.dist <= 800.0f;
}
} // namespace EmpiresSkirmishLogic

#endif
