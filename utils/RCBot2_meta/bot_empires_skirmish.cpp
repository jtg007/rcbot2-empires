// Infantry skirmish movement (TODO 3.25): while a visible enemy soldier is inside the bot's
// effective weapon band, the bot no longer runs straight at him (APPROACH_ENEMY ended nose to nose).
// Beyond the band it keeps advancing (no long-range standoffs, user 23.11.). Inside it side-steps in
// short irregular bursts away from the enemy's aim, backs off when too close, reloading or badly
// hurt, and only rarely stops for a short crouched burst; it shoots all the time through the normal
// handleWeapons() path. Rules follow YaPB's attackMovement (strafe side from the enemy's facing,
// 30 % side swap, 0.3-0.8 s re-decision, back off under ~100 and while reloading, stand still in a
// corridor) without its long-range "stay".
//
// No new hang spots: every step target is snapped to the navmesh (no drop, no climb > 40) and
// hull-traced from the bot (walls, buildings, other players). A step without progress flips the
// side at once; repeated blocks escalate (stage 1: stand and crouch, stage 2: hand the fight back to
// the old approach for a while), each with a stall-escalate line.
#include "bot_empires.h"
#include "bot_empires_fire_line.h"
#include "in_buttons.h"
#include "bot_empires_skirmish_logic.h"
#include "bot_globals.h"
#include "bot_getprop.h"
#include "bot_navmesh_api.h"
#include "bot_schedule.h"
#include "bot_buttons.h"
#include "bot_cvars.h"
#include "bot_weapons.h"
#include "bot_empires_team_director.h"
#include "iplayerinfo.h"
#include <algorithm>
#include <cmath>
#include <cstring>

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player); // bot_empires_vehicle.cpp
bool EmpiresVehicleAlive(const CBotEmpires* bot, const edict_t* vehicle); // bot_empires_vehicle.cpp
bool EmpiresVehicleDamageTotal(const edict_t* e, float& out);                  // bot_empires_vehicle.cpp

extern IServerGameEnts* servergameents;

namespace
{
constexpr float kStepLength = 150.0f;      // side step target distance
constexpr float kShortStepLength = 80.0f; // tight corners and narrow flag approaches
constexpr float kMaxStepRise = 40.0f;      // navmesh climb limit
constexpr float kMaxStepDrop = 40.0f;      // keep away from ledges entirely
constexpr float kProgressCheck = 0.35f;    // seconds into a step before judging progress
constexpr float kMinStepSpeed = 25.0f;     // HU/s below which a step counts as blocked (firing bots walk ~45)
constexpr int kStage1Blocks = 4;           // blocked steps in one fight -> stand and crouch
constexpr int kStage2Blocks = 8;           // -> give the fight back to the approach task
constexpr float kStage2Pause = 15.0f;
constexpr float kCrouchRange = EmpiresSkirmishLogic::kCrouchRange; // short crouched bursts only beyond this
constexpr float kTooClose = 110.0f;        // always back off inside this
constexpr float kSightGrace = 1.0f;        // keep moving like in the fight this long after losing sight

// TODO 8.2 self-preservation.
constexpr float kShakenSeconds = 5.0f;     // cover / fall-back time after two teammates fell next to me
constexpr float kShakenCooldown = 20.0f;   // from the start: bots must still push on afterwards
constexpr float kShakenProgress = 1.0f;    // seconds on the way before judging progress
EmpiresTeamDirector::NearDeathRing s_nearDeaths[4];

class CSkirmishTraceFilter : public CTraceFilter
{
public:
	CSkirmishTraceFilter(const IHandleEntity* self, const IHandleEntity* enemy,
		const Vector& selfOrigin, int selfTeam)
		: m_self(self), m_enemy(enemy), m_selfOrigin(selfOrigin), m_selfTeam(selfTeam) {}
	bool ShouldHitEntity(IHandleEntity* entity, int) override
	{
		if (entity == m_self || entity == m_enemy)
			return false;
		// Volumes a player walks through. Bots fight on resource points, and the start-solid hit on
		// emp_resource_point rejected every step there (match 20261123-133220: 8 of 11 no-step
		// fights); same list as the navmesh stuck trace. Ammo crates are step-over props, and a
		// teammate pressed right next to our start (< 44 HU) caused startsolid on every direction
		// (coast 20261128-230321: 20/34 no-step fights).
		IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
		CBaseEntity* base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
		edict_t* e = base != nullptr && servergameents != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
		const char* name = e != nullptr ? e->GetClassName() : nullptr;
		if (name == nullptr)
			return true;
		if (std::strcmp(name, "emp_resource_point") == 0 ||
			std::strcmp(name, "emp_eng_restrict") == 0 ||
			std::strcmp(name, "emp_comm_restrict") == 0 ||
			std::strcmp(name, "emp_building_vehicle_physbox") == 0 ||
			std::strcmp(name, "emp_nf_ammo_crate") == 0 ||
			std::strcmp(name, "emp_imp_ammo_crate") == 0)
			return false;
		if (std::strcmp(name, "player") == 0 && CClassInterface::getTeam(e) == m_selfTeam &&
			(CBotGlobals::entityOrigin(e) - m_selfOrigin).Length2D() < 44.0f)
			return false;
		return true;
	}
private:
	const IHandleEntity* m_self;
	const IHandleEntity* m_enemy;
	Vector m_selfOrigin;
	int m_selfTeam;
};

// Preferred distance band from class and weapon (3.25, bot_empires_skirmish_logic.h): a shotgun
// closes in, a rifle keeps mid range, a sniper keeps its standoff.
EmpiresSkirmishLogic::SkirmishBandResult SkirmishBand(const CBotWeapon* weapon, int classId, bool rocketStandoff,
	bool hasRocket, float minDistOverride = 0.0f)
{
	EmpiresSkirmishLogic::SkirmishBandInput in;
	in.weaponMaxRange = weapon != nullptr && weapon->getWeaponInfo() != nullptr ? weapon->getPrimaryMaxRange() : 0.0f;
	in.weaponScoped = weapon != nullptr && weapon->getWeaponInfo() != nullptr && weapon->getWeaponInfo()->isScoped();
	in.classId = classId;
	in.enemyInVehicle = rocketStandoff;
	in.grenadierRpgEnabled = rcbot_empires_grenadier_rpg.GetBool();
	in.hasRocket = hasRocket;
	in.minDistOverride = minDistOverride;
	return EmpiresSkirmishLogic::ComputeSkirmishBand(in);
}
} // namespace

bool CBotEmpires::empiresSkirmishSpotSafe(const Vector& origin, const Vector& want, edict_t* enemy,
	Vector& out) const
{
	Vector spot = want;
	if (RCBotNavMesh::IsLoaded())
	{
		if (!RCBotNavMesh::ClosestPointOnMesh(want, 48.0f, spot) || (spot - want).Length2D() > 48.0f)
		{
			m_skirmish.rejectMask |= 1;
			return false;
		}
		const float dz = spot.z - origin.z;
		if (dz > kMaxStepRise || dz < -kMaxStepDrop)
		{
			m_skirmish.rejectMask |= 2;
			return false;
		}
		if (RCBotNavMesh::PointNearBuilding(spot, 24.0f))
		{
			m_skirmish.rejectMask |= 4;
			return false;
		}
	}
	if (enginetrace == nullptr)
		return false;

	CSkirmishTraceFilter filter(m_pEdict != nullptr ? m_pEdict->GetIServerEntity() : nullptr,
		enemy != nullptr ? enemy->GetIServerEntity() : nullptr,
		origin, m_pEdict != nullptr ? CClassInterface::getTeam(m_pEdict) : -1);
	trace_t hit;
	Ray_t ray;
	// Player hull lifted over steps; anything solid in between (wall, prop, building, teammate) blocks.
	ray.Init(origin + Vector(0, 0, 20), Vector(spot.x, spot.y, origin.z + 20),
		Vector(-17, -17, 0), Vector(17, 17, 50));
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
	if (hit.startsolid || hit.fraction < 0.99f)
	{
		m_skirmish.rejectMask |= hit.startsolid ? 32 : 8;
		if (m_skirmish.rejectHit[0] == 0 && hit.m_pEnt != nullptr)
		{
			const edict_t* hitEdict = servergameents != nullptr ? servergameents->BaseEntityToEdict(hit.m_pEnt) : nullptr;
			snprintf(m_skirmish.rejectHit, sizeof(m_skirmish.rejectHit), "%s",
				hitEdict != nullptr && hitEdict->GetClassName() != nullptr ? hitEdict->GetClassName() : "?");
		}
		return false;
	}

	// Floor under the target and halfway there: no hole or ledge on the way.
	for (const float f : {0.5f, 1.0f})
	{
		const Vector p = origin + (Vector(spot.x, spot.y, origin.z) - origin) * f;
		Ray_t down;
		down.Init(p + Vector(0, 0, 16), p - Vector(0, 0, kMaxStepDrop + 16));
		trace_t floor;
		enginetrace->TraceRay(down, MASK_PLAYERSOLID_BRUSHONLY, &filter, &floor);
		if (floor.fraction >= 1.0f || floor.startsolid)
		{
			m_skirmish.rejectMask |= 16;
			return false;
		}
	}
	out = spot;
	return true;
}

void CBotEmpires::takeEmpiresMovement(const char* why)
{
	if (m_footCombat.approachTaskIssued || !m_pSchedules->isEmpty() || m_navigationIntent.active)
	{
		m_footCombat.approachTaskIssued = false;
		m_footCombat.approachTarget = nullptr;
		cancelNavigationAttempt(why);
		// A cancelled provider can hand the intent to a fallback provider that keeps owning the
		// movement and silently rejects setMoveTo; end the intent outright.
		if (m_navigationIntent.active)
			finishNavigationIntent(RCBotNavigation::Result::CANCELLED, why);
		m_pSchedules->freeMemory();
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();
	}
}

void CBotEmpires::endEmpiresSkirmish(const char* reason)
{
	const bool keepPaused = reason != nullptr && std::strcmp(reason, "new-enemy") == 0;
	const bool died = reason != nullptr && std::strcmp(reason, "died") == 0;
	const bool resumeOrder = m_skirmish.pausedOrder && !keepPaused;
	if (!keepPaused)
		m_skirmish.pausedOrder = false;
	if (m_skirmish.active)
	{
		const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
		RCBOT_DIAG("[RCBOT2] skirmish end userid=%d reason=%s secs=%.1f steps=%d blocked=%d pauses=%d covers=%d odds_back=%d flanks=%d rear=%d class_mode=%d\n",
			engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, reason, now - m_skirmish.started,
			m_skirmish.steps, m_skirmish.blocks, m_skirmish.pauses, m_skirmish.covers, m_skirmish.oddsBack,
			m_skirmish.flanks, m_skirmish.rearHolds, m_skirmish.classMode);
		if (reason != nullptr && std::strcmp(reason, "enemy-lost") == 0 && rcbot_empires_nav_lookahead.GetBool())
		{
			edict_t* lost = m_skirmish.enemy.get();
			if (lost != nullptr && CBotGlobals::entityIsValid(lost) && CBotGlobals::entityIsAlive(lost) &&
				isEnemy(lost, false))
			{
				setLastEnemy(lost);
				m_footCombat.lastEnemyReported = false;
			}
		}
		m_skirmish.active = false;
		m_skirmish.enemy = nullptr;
		m_skirmish.phase = 0;
		m_skirmish.farSince = -1.0f;
		const int saved = m_iMoveLookPriority;
		setMoveLookPriority(MOVELOOK_OVERRIDE);
		stopMoving();
		setMoveLookPriority(saved);
	}
	if (resumeOrder && !died && m_commanderMove.routeIssued && !m_commanderMove.finished &&
		!m_commanderMove.failed && isAlive())
	{
		clearNavigationAttemptCooldownForStartAnchorRetry();
		m_commanderMove.routeIssued = false;
		m_commanderMove.retrying = true;
		if (m_commanderMove.synthetic)
		{
			m_commanderMove.testActive = true;
			m_commanderMove.testTarget = m_commanderMove.target;
		}
		RCBOT_DIAG("[RCBOT2] skirmish resume-order userid=%d reason=%s\n",
			engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, reason != nullptr ? reason : "?");
	}
}

bool CBotEmpires::handleEmpiresSkirmish()
{
	// 1 = all bots, 2 = NF only, 3 = BE only (side-by-side comparison against the old approach).
	const int skirmishMode = rcbot_empires_skirmish.GetInt();
	if (skirmishMode <= 0 || (skirmishMode >= 2 && skirmishMode != getTeam()) || gpGlobals == nullptr || engine == nullptr ||
		m_pSchedules == nullptr || m_pPlayerInfo == nullptr)
	{
		endEmpiresSkirmish("off");
		return false;
	}
	const float now = gpGlobals->curtime;
	trackEmpiresRocketShot(now);
	// Not run for a moment (vehicle, commander, action took the bot): the fight state is stale.
	if (m_skirmish.active && now - m_skirmish.tick > 0.5f)
		endEmpiresSkirmish("not-ticked");
	m_skirmish.tick = now;
	edict_t* enemy = m_pEnemy.get();
	const bool seen = enemy != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY) &&
		!hasSomeConditions(CONDITION_ENEMY_DEAD) && CBotGlobals::entityIsValid(enemy) &&
		CBotGlobals::entityIsAlive(enemy) && isEnemy(enemy, false) && isVisible(enemy);
	// Sight flickers for a moment during every side-step; healthy unpressured bots hand off to
	// corner pursuit after 0.70 s instead of strafing 2.5 s in front of an empty wall (TODO 61).
	const bool reloadCheck = getCurrentWeapon() != nullptr && getCurrentWeapon()->getWeaponEntity() != nullptr &&
		([&]() { bool r = false; return readEmpiresEntityBoolProperty(getCurrentWeapon()->getWeaponEntity(), "m_bInReload", r) && r; })();
	const float sightGrace = EmpiresSkirmishLogic::SkirmishSightGraceEx(
		rcbot_empires_skirmish_continuity.GetBool(), m_skirmish.pausedOrder,
		getHealthPercent(), m_skirmish.enemies > m_skirmish.allies + 1, reloadCheck);
	if (seen)
		m_skirmish.lastSeen = now;
	else if (m_skirmish.active && (now - m_skirmish.lastSeen < sightGrace ||
		(m_skirmish.phase >= 4 && now < m_skirmish.phaseUntil)))
	{
		edict_t* held = m_skirmish.enemy.get();
		if (held != nullptr && CBotGlobals::entityIsValid(held) && CBotGlobals::entityIsAlive(held) &&
			isEnemy(held, false))
			enemy = held;
	}
	const bool valid = seen || (enemy != nullptr && enemy == m_skirmish.enemy.get() && m_skirmish.active);
	// Only soldiers on foot: vehicles and buildings keep their own handling.
	const int enemyIndex = valid ? engine->IndexOfEdict(enemy) : 0;
	const bool enemyPlayer = valid && enemyIndex > 0 && enemyIndex <= gpGlobals->maxClients;
	const bool inVehicle = enemyPlayer && EmpiresVehiclePlayerVehicle(this, enemy) >= 0;
	int classId = -1;
	{
		bool desired = false, desiredKnown = false;
		const char* prop = nullptr;
		if (!readEmpiresClass(m_pEdict, classId, desired, desiredKnown, prop))
			classId = -1;
	}
	// Step 6: a grenadier with rockets keeps a stand-off distance to a vehicle and fires the RPG
	// from there (getBestWeapon picks it from 300 HU on) instead of running at it.
	const bool rocketStandoff = inVehicle && classId == EMP_CLASS_GRENADIER &&
		rcbot_empires_grenadier_rpg.GetBool() && empiresHasRocket();
	if (!enemyPlayer || (inVehicle && !rocketStandoff))
	{
		endEmpiresSkirmish(valid ? "not-soldier" : "enemy-lost");
		return false;
	}
	const EmpiresActionOwner curOwner = evaluateEmpiresActionOwner().owner;
	const bool ownerBlocksSkirmish =
		curOwner != EmpiresActionOwner::NONE &&
		curOwner != EmpiresActionOwner::SKIRMISH_COMBAT &&
		curOwner != EmpiresActionOwner::COMMANDER_MOVE;
	if (now < m_skirmish.disabledUntil || EmpiresIsEngibot(m_pEdict) || ownerBlocksSkirmish)
	{
		endEmpiresSkirmish("busy");
		return false;
	}
	// A bot still walking to its capture keeps the existing relevance gate.
	if (m_capture.approachIssued && !m_footCombat.approachTaskIssued &&
		isEmpiresCaptureApproachPointStillValid())
	{
		endEmpiresSkirmish("capture");
		return false;
	}

	const Vector origin = getOrigin();
	Vector toEnemy = CBotGlobals::entityOrigin(enemy) - origin;
	toEnemy.z = 0.0f;
	const float dist = toEnemy.Length2D();
	if (dist < 1.0f)
	{
		endEmpiresSkirmish("overlap");
		return false;
	}
	toEnemy /= dist;

	// Grenadiers: far capped at 880 (the mortar takes 900+), near >= 400 with rockets (splash);
	// rocket standoff against a vehicle 550..1300.
	// Wave 2: rcbot_empires_skirmish_min_dist raises close-range floor (except shotguns) without
	// interfering with active build/flag/revive interactions.
	const bool activeInteraction = m_buildAssign.stage >= 2 || isEmpiresEngineerRepairActionActive() ||
		m_deploy.stage > 0 || m_revive.target != 0 ||
		(m_navGoal.active && m_navGoal.arrivedAtCapture && now < m_navGoal.holdUntil);
	const float minDistOverride = activeInteraction ? 0.0f : (std::max)(0.0f, rcbot_empires_skirmish_min_dist.GetFloat());
	const EmpiresSkirmishLogic::SkirmishBandResult band = SkirmishBand(getCurrentWeapon(), classId, rocketStandoff,
		classId == EMP_CLASS_GRENADIER && empiresHasRocket(), minDistOverride);
	const EmpiresHumanFeel::PersonalityWeights pw = getEmpiresPersonalityWeights();
	const EmpiresSquadDoctrine::InfantryDoctrineProfile sqDoc = getEmpiresInfantryDoctrine(classId);
	const float combinedBandScale = EmpiresSquadDoctrine::ClampCombinedBandScale(pw.skirmishBandScale, sqDoc.bandScale);
	const float nearDist = band.nearDist * combinedBandScale;
	const float farDist = band.farDist * combinedBandScale;
	// Step 6: scouts (and flanker-personality riflemen at closer range) circle to the other side
	// of an enemy a teammate fights; engineers stay behind that teammate.
	const Vector enemyPos = CBotGlobals::entityOrigin(enemy);
	Vector allyPos;
	float allyDist = 0.0f;
	const bool flankerRifleman = rcbot_empires_personalities.GetBool() &&
		getEmpiresPersonality() == EmpiresHumanFeel::Personality::FLANKER &&
		classId == EMP_CLASS_RIFLEMAN && dist <= 900.0f;
	const bool scoutFlank = !rocketStandoff && (classId == EMP_CLASS_SCOUT || flankerRifleman) &&
		rcbot_empires_scout_flank.GetBool() && findEmpiresFrontAlly(enemy, enemyPos, allyPos, allyDist);
	const bool engineerRear = !rocketStandoff && classId == EMP_CLASS_ENGINEER &&
		rcbot_empires_engineer_rear.GetBool() && findEmpiresFrontAlly(enemy, enemyPos, allyPos, allyDist) &&
		allyDist < dist + 300.0f;
	// Hysteresis: once skirmishing, the approach takes over only well outside the band.
	const float leaveDist = EmpiresSkirmishLogic::ComputeLeaveDist(farDist, m_skirmish.active, scoutFlank, engineerRear);
	// Use the same contact distance for free movement and for pausing a move order.
	const float engageDist = rcbot_empires_skirmish_engage_dist.GetFloat();
	const bool infantryContact = !inVehicle && (seen ||
		(m_skirmish.active && now - m_skirmish.lastSeen < sightGrace));
	const float contactDist = infantryContact ? (std::max)(leaveDist, engageDist) : leaveDist;
	const bool orderActive = m_commanderMove.routeIssued && !m_commanderMove.finished &&
		!m_commanderMove.failed;
	if (orderActive && !m_skirmish.pausedOrder)
	{
		EmpiresSkirmishLogic::OrderPauseInput pauseIn;
		pauseIn.enabled = rcbot_empires_skirmish_pause_order.GetBool();
		pauseIn.orderActive = true;
		pauseIn.busyAction = commanderDutyBlocksSideTasks() || empiresVehicleOwnsBot() ||
			EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 || m_commanderEntry.stage != 0 ||
			m_commanderBuild.stage != 0 || m_buildAssign.stage >= 2 || isEmpiresEngineerRepairActionActive() ||
			isEmpiresEngineerBuildActionActive() ||
			isEmpiresMortarActionActive() || m_turretAttack.rocketUntil > 0.0f || m_deploy.stage > 0 ||
			isEmpiresMineActionActive() || isEmpiresEngineerResupplyActionActive() ||
			isEmpiresHealPatientWaiting() || empiresSeekMedicActive();
		pauseIn.enemyVisible = seen;
		pauseIn.enemyInVehicle = inVehicle;
		pauseIn.rocketStandoff = rocketStandoff;
		pauseIn.enemyDist = dist;
		pauseIn.leaveDist = contactDist;
		pauseIn.classId = classId;
		pauseIn.recentlyHurt = (now - m_skirmish.lastPolledHurtAt) < 3.0f;
		pauseIn.humanOrderStrict = hasActiveHumanCommanderOrder();
		if (!EmpiresSkirmishLogic::ShouldSkirmishPauseOrder(pauseIn))
			return false;
		m_skirmish.pausedOrder = true;
		RCBOT_DIAG("[RCBOT2] skirmish pause-order userid=%d enemy_userid=%d dist=%.0f class=%d hurt=%d\n",
			engine->GetPlayerUserId(m_pEdict), engine->GetPlayerUserId(enemy), dist, classId,
			pauseIn.recentlyHurt ? 1 : 0);
	}
	const bool continuity = rcbot_empires_skirmish_continuity.GetBool();
	if (dist > contactDist)
	{
		if (m_skirmish.farSince < 0.0f)
			m_skirmish.farSince = now;
		if (EmpiresSkirmishLogic::ShouldEndSkirmishFar(continuity, m_skirmish.active, now - m_skirmish.farSince))
		{
			m_skirmish.farSince = -1.0f;
			endEmpiresSkirmish("enemy-far");
		}
		// Within the grace the fight (and a paused order) stays; the normal attack handling aims meanwhile.
		return false;
	}
	m_skirmish.farSince = -1.0f;

	IPlayerInfo* enemyInfoProgress = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(enemy) : nullptr;
	const int enemyHpNow = enemyInfoProgress != nullptr ? enemyInfoProgress->GetHealth() : -1;
	// Wave 2: seamless target switch on new-enemy without restarting skirmish state or causing zoom hangs.
	if (m_skirmish.active && m_skirmish.enemy.get() != enemy)
	{
		// Same fight, other target: keep phase, cover and step counters (contact cover stays on 12 s cooldown).
		RCBOT_DIAG("[RCBOT2] skirmish switch userid=%d enemy_userid=%d dist=%.0f secs=%.1f\n",
			engine->GetPlayerUserId(m_pEdict), engine->GetPlayerUserId(enemy), dist, now - m_skirmish.started);
		m_skirmish.enemy = enemy;
		m_skirmish.progressAt = now;
		m_skirmish.lastEnemyHp = enemyHpNow;
		const CBotWeapon* curWep = getCurrentWeapon();
		const bool curScoped = curWep != nullptr && curWep->getWeaponInfo() != nullptr &&
			curWep->getWeaponInfo()->isScoped();
		if (!curScoped || dist < 600.0f)
			resetEmpiresZoomIfNeeded("skirmish-switch", false);
		calloutEmpiresEnemy(enemy);
	}
	else if (!m_skirmish.active)
	{
		m_skirmish.active = true;
		m_skirmish.enemy = enemy;
		m_skirmish.started = now;
		m_skirmish.progressAt = now;
		m_skirmish.lastEnemyHp = enemyHpNow;
		m_skirmish.phaseUntil = 0.0f;
		m_skirmish.phase = 0;
		m_skirmish.steps = m_skirmish.blocks = m_skirmish.pauses = 0;
		m_skirmish.covers = m_skirmish.oddsBack = 0;
		m_skirmish.flanks = m_skirmish.rearHolds = 0;
		m_skirmish.classMode = 0;
		m_skirmish.noStepLogged = false;
		m_skirmish.oddsAt = 0.0f;
		m_skirmish.stage = 0;
		m_skirmish.side = sqDoc.preferredSideSign != 0 ? sqDoc.preferredSideSign : (randomInt(0, 1) == 0 ? -1 : 1);
		RCBOT_DIAG("[RCBOT2] skirmish start userid=%d enemy_userid=%d dist=%.0f band=%.0f-%.0f class=%d vehicle=%d flank=%d rear=%d role=%s\n",
			engine->GetPlayerUserId(m_pEdict), engine->GetPlayerUserId(enemy), dist, nearDist, farDist,
			classId, inVehicle ? 1 : 0, scoutFlank ? 1 : 0, engineerRear ? 1 : 0,
			EmpiresSquadDoctrine::InfantryRoleName(sqDoc.role));
		calloutEmpiresEnemy(enemy);
	}
	else
	{
		if (enemyHpNow > 0 && (m_skirmish.lastEnemyHp < 0 || enemyHpNow < m_skirmish.lastEnemyHp))
		{
			m_skirmish.progressAt = now;
			m_skirmish.lastEnemyHp = enemyHpNow;
		}
		else if (seen && m_footCombat.fireLineBlockedSince >= 0.0f &&
			EmpiresFireLine::ShouldBreakGrateStandoff(engine->Time() - m_footCombat.fireLineBlockedSince))
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=skirmish stage=2 reason=fireline-blocked userid=%d secs=%.1f\n",
				engine->GetPlayerUserId(m_pEdict), engine->Time() - m_footCombat.fireLineBlockedSince);
			m_footCombat.fireLineBlockedSince = -1.0f;
			m_skirmish.disabledUntil = now + 6.0f;
			endEmpiresSkirmish("fireline-blocked");
			return false;
		}
		else if (EmpiresSkirmishLogic::ShouldEscalateSkirmishNoProgress(now - m_skirmish.progressAt))
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=skirmish stage=2 reason=no-progress userid=%d secs=%.1f\n",
				engine->GetPlayerUserId(m_pEdict), now - m_skirmish.progressAt);
			m_skirmish.disabledUntil = now + 12.0f;
			endEmpiresSkirmish("no-progress");
			return false;
		}
	}
	// Helpers with rifles are no use against a vehicle.
	if (seen && !inVehicle)
		postEmpiresContact(enemyPos);
	// TODO 3.25 (AP 6): Rifleman HE frag grenade against clustered enemy infantry or enemies
	// who just ducked behind cover during a skirmish (owned-weapon only, friendly-fire safe).
	if (classId == EMP_CLASS_RIFLEMAN && !inVehicle && m_infantryGrenade.throwUntil <= now &&
		now >= m_infantryGrenade.nextThrowAt && m_rpg.guideUntil <= 0.0f &&
		!EmpiresIsEngibot(m_pEdict) && playerinfomanager != nullptr)
	{
		const int myTeam = getTeam();
		const int enemyTeam = myTeam == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
		const char* heName = myTeam == EMP_TEAM_BE ? "weapon_emp_imp_explosive_grenade" : "weapon_emp_nf_explosive_grenade";
		edict_t* heEnt = nullptr;
		int ammoType = -1;
		if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
		{
			for (int s = 0; s < MAX_WEAPONS && heEnt == nullptr; ++s)
			{
				if (!weapons[s].IsValid())
					continue;
				const int eIdx = weapons[s].GetEntryIndex();
				if (eIdx <= 0 || eIdx >= gpGlobals->maxEntities)
					continue;
				edict_t* w = engine->PEntityOfEntIndex(eIdx);
				if (w == nullptr || w->IsFree() || w->GetClassName() == nullptr ||
					w->m_NetworkSerialNumber != weapons[s].GetSerialNumber())
					continue;
				if (std::strcmp(w->GetClassName(), heName) == 0)
				{
					heEnt = w;
					int sec = -1;
					CClassInterface::getAmmoTypes(heEnt, &ammoType, &sec);
				}
			}
		}
		const int heAmmo = (heEnt != nullptr && ammoType >= 0) ? getAmmo(ammoType) : 0;
		if (heEnt != nullptr && heAmmo > 0)
		{
			int clustered = 0;
			bool allyClose = false;
			for (int p = 1; p <= gpGlobals->maxClients; ++p)
			{
				edict_t* pe = engine->PEntityOfEntIndex(p);
				if (pe == nullptr || pe->IsFree() || pe == m_pEdict || !CBotGlobals::entityIsAlive(pe))
					continue;
				const int pTeam = CClassInterface::getTeam(pe);
				const float d = (CBotGlobals::entityOrigin(pe) - enemyPos).Length2D();
				if (pTeam == myTeam && d < EmpiresSkirmishLogic::kInfantryGrenadeAllySafeDist)
					allyClose = true;
				else if (pTeam == enemyTeam && EmpiresVehiclePlayerVehicle(this, pe) < 0 &&
					d <= EmpiresSkirmishLogic::kInfantryGrenadeClusterRadius)
					++clustered;
			}
			const float maxHp = static_cast<float>((std::max)(1, m_pPlayerInfo->GetMaxHealth()));
			const float hpFrac = static_cast<float>(m_pPlayerInfo->GetHealth()) / maxHp;
			const float unseenAgo = now - m_skirmish.lastSeen;
			EmpiresSkirmishLogic::InfantryGrenadeInput gin;
			gin.enabled = true;
			gin.hasHeGrenade = true;
			gin.ammo = heAmmo;
			gin.onCooldown = false;
			gin.dist = dist;
			gin.healthFraction = hpFrac;
			gin.clusteredEnemies = clustered;
			gin.enemyDuckedInCover = !seen && unseenAgo >= 0.35f && unseenAgo <= 2.2f;
			gin.allyTooClose = allyClose;
			if (EmpiresSkirmishLogic::ShouldThrowInfantryGrenade(gin) &&
				empiresGrenadeLineClear(enemyPos, enemy))
			{
				m_infantryGrenade.weaponName = heName;
				m_infantryGrenade.target = enemyPos;
				m_infantryGrenade.releaseAt = now + 0.25f;
				m_infantryGrenade.throwUntil = now + 0.55f;
				m_infantryGrenade.nextThrowAt = now + EmpiresSkirmishLogic::kInfantryGrenadeCooldown;
				if (m_pButtons != nullptr)
					m_pButtons->letGo(IN_ATTACK);
				m_iButtons &= ~IN_ATTACK;
				wantToShoot(false);
				selectWeaponName(heName);
				RCBOT_DIAG("[RCBOT2] infantry-grenade throw userid=%d reason=%s dist=%.0f cluster=%d ammo=%d\n",
					engine->GetPlayerUserId(m_pEdict),
					gin.clusteredEnemies >= 2 ? "cluster" : "cover", dist, clustered, heAmmo);
			}
		}
	}
	// Take the movement over from the approach route and any navigation intent, once.
	takeEmpiresMovement("skirmish");

	const Vector side(-toEnemy.y, toEnemy.x, 0.0f);
	const int userId = engine->GetPlayerUserId(m_pEdict);

	// Progress: a step that does not move flips the side at once and counts as a block.
	if ((m_skirmish.phase == 1 || m_skirmish.phase == 4) && now - m_skirmish.phaseStarted > kProgressCheck &&
		m_vVelocity.Length2D() < kMinStepSpeed)
	{
		++m_skirmish.blocks;
		RCBOT_DIAG("[RCBOT2] skirmish blocked userid=%d at=(%.0f %.0f %.0f) goal=(%.0f %.0f %.0f) vel=%.0f move_valid=%d nav_owned=%d nav_intent=%d ducking=%d\n",
			userId, origin.x, origin.y, origin.z, m_skirmish.goal.x, m_skirmish.goal.y, m_skirmish.goal.z,
			m_vVelocity.Length2D(), moveToIsValid() ? 1 : 0, m_navigationMovementOwned ? 1 : 0,
			m_navigationIntent.active ? 1 : 0, (CClassInterface::getFlags(m_pEdict) & FL_DUCKING) ? 1 : 0);
		m_skirmish.side = -m_skirmish.side;
		m_skirmish.phaseUntil = 0.0f;
		if (m_skirmish.blocks == kStage1Blocks && m_skirmish.stage < 1)
		{
			m_skirmish.stage = 1;
			RCBOT_DIAG("[RCBOT2] stall-escalate who=skirmish stage=1 reason=steps-blocked userid=%d blocked=%d at=(%.0f %.0f %.0f)\n",
				userId, m_skirmish.blocks, origin.x, origin.y, origin.z);
		}
		else if (m_skirmish.blocks >= kStage2Blocks)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=skirmish stage=2 reason=steps-blocked userid=%d blocked=%d at=(%.0f %.0f %.0f)\n",
				userId, m_skirmish.blocks, origin.x, origin.y, origin.z);
			m_skirmish.disabledUntil = now + kStage2Pause;
			endEmpiresSkirmish("blocked");
			return false;
		}
	}

	if (m_skirmish.phase >= 4 && now < m_skirmish.phaseUntil && now - m_skirmish.phaseStarted > 1.0f)
	{
		const CBotWeapon* held = getCurrentWeapon();
		if (!(held != nullptr && held->clipEmptyWithReserve(this)) && getHealthPercent() >= sqDoc.hurtCoverHpThreshold &&
			!(m_skirmish.enemies >= m_skirmish.allies + 2) && !empiresShaken(now))
			m_skirmish.phaseUntil = now;
	}
	if (now >= m_skirmish.phaseUntil)
	{
		const CBotWeapon* weapon = getCurrentWeapon();
		const bool clipEmptyReload = weapon != nullptr && weapon->clipEmptyWithReserve(this);
		const bool earlyReloadCover = sqDoc.earlyReloadCoverHpThreshold > 0.0f && !rocketStandoff &&
			weapon != nullptr && weapon->getWeaponInfo() != nullptr && !weapon->getWeaponInfo()->isScoped() &&
			getHealthPercent() < sqDoc.earlyReloadCoverHpThreshold &&
			weapon->getClip1(this) > 0 && weapon->getClip1(this) <= 2 && weapon->getAmmo(this) > 0;
		const bool reloading = clipEmptyReload || earlyReloadCover;
		const bool hurtBadly = getHealthPercent() < sqDoc.hurtCoverHpThreshold;
		// Step 2: weigh the fight. Outnumbered -> give ground; ahead -> press in.
		int allies = 0, enemies = 1;
		const bool useOdds = rcbot_empires_fight_odds.GetBool();
		if (useOdds)
		{
			if (now >= m_skirmish.oddsAt)
			{
				countEmpiresFightOdds(origin, m_skirmish.allies, m_skirmish.enemies);
				m_skirmish.oddsAt = now + 0.5f;
			}
			allies = m_skirmish.allies;
			enemies = (std::max)(1, m_skirmish.enemies);
		}
		// TODO 8.2: two teammates just fell next to me -> give ground and break the sight like outnumbered.
		const bool shaken = empiresShaken(now);
		const bool outnumbered = (useOdds && enemies >= allies + 2) || shaken;
		const bool ahead = useOdds && allies >= enemies;
		const char* mode = "strafe";
		if (dist < nearDist || dist < kTooClose || reloading || hurtBadly || outnumbered)
		{
			mode = "back";
			if (outnumbered && !(dist < nearDist || reloading || hurtBadly))
				++m_skirmish.oddsBack;
		}
		else if (dist > (ahead ? nearDist * sqDoc.aheadAdvanceMult : farDist * sqDoc.baseAdvanceFarMult))
			mode = "advance";

		// Side away from the enemy's aim (YaPB): stay on the side of his facing line we are on,
		// with a 30 % swap so the pattern does not become predictable.
		IPlayerInfo* enemyInfo = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(enemy) : nullptr;
		if (enemyInfo != nullptr)
		{
			Vector fwd, right;
			AngleVectors(enemyInfo->GetAbsAngles(), &fwd, &right, nullptr);
			const float onRight = (origin - enemyPos).Dot(right);
			m_skirmish.side = side.Dot(right) * onRight >= 0.0f ? 1 : -1;
		}
		if (randomFloat(0.0f, 1.0f) < pw.sideSwapChance)
			m_skirmish.side = -m_skirmish.side;

		// Etappe C3: OVERWATCH maintains a 200-300 HU depth/lateral offset behind/beside squadmates
		// instead of stacking on the same firing point as the Breacher.
		if (sqDoc.role == EmpiresSquadDoctrine::InfantryRole::OVERWATCH && !rocketStandoff &&
			!scoutFlank && !engineerRear && playerinfomanager != nullptr)
		{
			int mySquad = 0;
			if (readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", mySquad) && mySquad > 0)
			{
				const int myTeam = getTeam();
				float closestMateEnemyDist = 1.0e9f;
				bool foundFrontMate = false;
				Vector stackedMatePos(0.0f, 0.0f, 0.0f);
				float stackedMateDist = EmpiresSquadDoctrine::kSquadStackingDistHu;
				bool foundStackedMate = false;
				for (int i = 1; i <= gpGlobals->maxClients; ++i)
				{
					edict_t* mate = engine->PEntityOfEntIndex(i);
					if (mate == nullptr || mate->IsFree() || mate == m_pEdict)
						continue;
					IPlayerInfo* mInfo = playerinfomanager->GetPlayerInfo(mate);
					if (mInfo == nullptr || !mInfo->IsConnected() || mInfo->IsDead() || mInfo->IsObserver() ||
						mInfo->GetTeamIndex() != myTeam || mInfo->GetHealth() <= 0 ||
						EmpiresPlayerLifeStateDead(mate) || EmpiresVehiclePlayerVehicle(this, mate) >= 0)
						continue;
					int mSq = 0;
					if (!readEmpiresEntityIntProperty(mate, "m_iSquad", mSq) || mSq != mySquad)
						continue;
					const Vector mPos = CBotGlobals::entityOrigin(mate);
					const float dMate = (mPos - origin).Length2D();
					if (dMate < stackedMateDist)
					{
						stackedMateDist = dMate;
						stackedMatePos = mPos;
						foundStackedMate = true;
					}
					if (dMate <= 900.0f)
					{
						const float mEnemyDist = (mPos - enemyPos).Length2D();
						if (mEnemyDist < closestMateEnemyDist)
						{
							closestMateEnemyDist = mEnemyDist;
							foundFrontMate = true;
						}
					}
				}
				if (foundStackedMate)
				{
					const float mateSideDot = (stackedMatePos - origin).Dot(side);
					m_skirmish.side = mateSideDot > 10.0f ? -1 :
						(mateSideDot < -10.0f ? 1 : (sqDoc.preferredSideSign != 0 ? sqDoc.preferredSideSign : m_skirmish.side));
				}
				else if (sqDoc.preferredSideSign != 0 && m_skirmish.steps == 0)
				{
					m_skirmish.side = sqDoc.preferredSideSign;
				}
				if (foundFrontMate && closestMateEnemyDist < dist + 100.0f)
				{
					const float desiredDepth = closestMateEnemyDist + sqDoc.depthOffsetHu * 0.75f;
					if (mode[0] == 'a' && dist <= desiredDepth + 80.0f)
						mode = "strafe";
					else if (mode[0] != 'b' && dist < closestMateEnemyDist + 100.0f)
						mode = "back";
				}
			}
		}

		// Step 6 class roles.
		m_skirmish.classMode = rocketStandoff ? 2 : 0;
		if (scoutFlank && mode[0] != 'b')
		{
			// Circle away from the teammate (seen from the enemy) until about 100 degrees apart,
			// so the enemy cannot watch both. Moving along +side turns us clockwise around him.
			Vector allyRel = allyPos - enemyPos;
			Vector mineRel = origin - enemyPos;
			allyRel.z = mineRel.z = 0.0f;
			const float al = allyRel.Length2D();
			const float ml = mineRel.Length2D();
			const float cosApart = al > 1.0f && ml > 1.0f ? allyRel.Dot(mineRel) / (al * ml) : 1.0f;
			if (cosApart > -0.17f)
			{
				const float cross = allyRel.x * mineRel.y - allyRel.y * mineRel.x;
				m_skirmish.side = cross > 0.0f ? -1 : 1;
				mode = "flank";
				m_skirmish.classMode = 1;
				++m_skirmish.flanks;
			}
		}
		else if (engineerRear)
		{
			// Never in front of the teammate: at least 150 behind him, no advancing.
			if (dist < allyDist + 150.0f)
				mode = "back";
			else if (mode[0] == 'a')
				mode = "strafe";
			m_skirmish.classMode = 3;
			++m_skirmish.rearHolds;
		}

		const char* heldWepName = (weapon != nullptr && weapon->getWeaponInfo() != nullptr) ?
			weapon->getWeaponInfo()->getWeaponName() : nullptr;
		const bool rifleCrouchEnable = rcbot_empires_rifle_crouch_fire.GetBool();
		const bool isRifleman = (classId == EMP_CLASS_RIFLEMAN);
		const bool isLmg = EmpiresSkirmishLogic::IsHeavyAutoOrPrecisionRifle(heldWepName);
		const float effCrouchChance = (rifleCrouchEnable && isRifleman)
			? (std::max)(band.crouchChance, isLmg ? 0.85f : 0.65f)
			: band.crouchChance;
		const bool wantRifleCrouch = EmpiresSkirmishLogic::ShouldRifleCrouchFire(
			rifleCrouchEnable, classId, isLmg, dist,
			mode[0] == 's' || isLmg, reloading || hurtBadly || outnumbered);
		bool pause = (wantRifleCrouch && isLmg) ||
			EmpiresSkirmishLogic::ShouldCrouchPause(m_skirmish.stage >= 1, mode[0] == 's', dist,
				m_skirmish.phase, effCrouchChance, randomFloat(0.0f, 1.0f));

		Vector target;
		bool found = false;
		const char* coverReason = nullptr;
		m_skirmish.rejectMask = 0;
		m_skirmish.rejectHit[0] = 0;
		// Step 3: reloading, badly hurt or outnumbered -> break the line of sight if a safe spot
		// is close, crouch there until reloaded (max 3.5 s), then the fight resumes or the
		// last-known search peeks out.
		// Wave 2 / Wave 4: clamp skirmish steps inside target-typed Guard-Order, Move-Anchor, or human SL follow leash.
		bool leashActive = false;
		Vector leashAnchor = vec3_origin;
		float leashRadius = EmpiresPriority::kGuardLeashRadius;
		{
			int hType = 0;
			int hTargetEnt = 0;
			EmpiresPriority::GuardTargetKind followKind = EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
			if (hasActiveHumanCommanderOrder(&hType, &hTargetEnt, &leashAnchor) && hType == EmpiresPriority::kOrderGuard)
			{
				leashActive = true;
				leashRadius = EmpiresPriority::LeashProfileForGuardTarget(
					classifyEmpiresGuardTarget(hTargetEnt)).combatLeashRadius;
			}
			else if (hasActiveEmpiresMoveAnchor())
			{
				leashActive = true;
				leashAnchor = m_moveAnchor.pos;
				leashRadius = EmpiresPriority::kMoveAnchorRadius;
			}
			else if (getEmpiresFollowHumanSquadLeaderAnchor(leashAnchor, followKind))
			{
				leashActive = true;
				leashRadius = EmpiresPriority::LeashProfileForGuardTarget(followKind).combatLeashRadius;
			}
		}
		auto stepWithinLeash = [&](const Vector& spot) -> bool {
			if (!leashActive)
				return true;
			const float curD = (origin - leashAnchor).Length2D();
			const float nextD = (spot - leashAnchor).Length2D();
			return nextD <= leashRadius || nextD < curD;
		};

		const bool breacherDelayReloadCover = sqDoc.reloadCoverDelayCloseDist > 0.0f &&
			reloading && !hurtBadly && !outnumbered && dist <= sqDoc.reloadCoverDelayCloseDist &&
			getHealthPercent() >= 0.50f;
		const bool tacticalCover = !pause && mode[0] == 'b' &&
			((reloading && !breacherDelayReloadCover) || hurtBadly || outnumbered) &&
			rcbot_empires_fight_cover.GetBool();
		const bool initialCover = !pause && !tacticalCover && rcbot_empires_fight_cover.GetBool() &&
			EmpiresSkirmishLogic::ShouldTryContactCoverAfterOpening(rcbot_empires_skirmish_contact_cover.GetBool(),
				m_skirmish.steps, m_skirmish.covers, dist, nearDist, rocketStandoff,
				now < m_skirmish.contactCoverCooldownUntil, recentlyHurt(2.0f), outnumbered);
		if ((tacticalCover || initialCover) && findEmpiresSkirmishCover(origin, enemy, toEnemy, target) &&
			stepWithinLeash(target))
		{
			coverReason = tacticalCover ? (reloading ? "reload" : hurtBadly ? "hurt" : shaken ? "shaken" : "outnumbered") : "contact";
			if (!tacticalCover)
				m_skirmish.contactCoverCooldownUntil = now + EmpiresSkirmishLogic::kContactCoverCooldown;
		}
		Vector stepDirections[3];
		for (int attempt = 0; attempt < 3 && !pause && coverReason == nullptr; ++attempt)
		{
			const float s = static_cast<float>(attempt == 1 ? -m_skirmish.side : m_skirmish.side);
			Vector dir;
			if (mode[0] == 'b')
				dir = attempt < 2 ? side * s * 0.5f - toEnemy : side * static_cast<float>(m_skirmish.side);
			else if (mode[0] == 'a')
				dir = attempt < 2 ? side * s * 0.7f + toEnemy : toEnemy;
			else if (mode[0] == 'f')
				dir = attempt < 2 ? side * s + toEnemy * (dist > (nearDist + farDist) * 0.5f ? 0.5f : -0.2f) : toEnemy;
			else
				dir = attempt < 2 ? side * s : (dist < (nearDist + farDist) * 0.5f ? -toEnemy : toEnemy);
			dir.NormalizeInPlace();
			stepDirections[attempt] = dir;
			if (empiresSkirmishSpotSafe(origin, origin + dir * kStepLength, enemy, target) &&
				stepWithinLeash(target))
			{
				found = true;
				if (attempt == 1)
					m_skirmish.side = -m_skirmish.side;
				break;
			}
		}
		if (!pause && !found && coverReason == nullptr)
		{
			for (const Vector& dir : stepDirections)
				if (empiresSkirmishSpotSafe(origin, origin + dir * kShortStepLength, enemy, target) &&
					(target - origin).Length2D() >= 48.0f && stepWithinLeash(target))
				{
					found = true;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=skirmish stage=1 reason=short-step userid=%d at=(%.0f %.0f %.0f) to=(%.0f %.0f %.0f)\n",
						userId, origin.x, origin.y, origin.z, target.x, target.y, target.z);
					break;
				}
			if (!found && !m_skirmish.noStepLogged && seen && !tacticalCover && rcbot_empires_fight_cover.GetBool() &&
				findEmpiresSkirmishCover(origin, enemy, toEnemy, target) && stepWithinLeash(target))
			{
				coverReason = "blocked-steps";
				m_skirmish.noStepLogged = true;
				RCBOT_DIAG("[RCBOT2] stall-escalate who=skirmish stage=2 reason=blocked-steps-cover userid=%d\n", userId);
			}
		}
		if (coverReason != nullptr)
		{
			m_skirmish.phase = 4;
			m_skirmish.goal = target;
			++m_skirmish.covers;
			m_skirmish.phaseStarted = now;
			m_skirmish.phaseUntil = now + sqDoc.coverWaitMaxSeconds;
			RCBOT_DIAG("[RCBOT2] skirmish cover userid=%d reason=%s at=(%.0f %.0f %.0f) spot=(%.0f %.0f %.0f) allies=%d enemies=%d\n",
				userId, coverReason, origin.x, origin.y, origin.z, target.x, target.y, target.z, allies, enemies);
		}
		else if (found)
		{
			m_skirmish.phaseStarted = now;
			m_skirmish.phase = 1;
			m_skirmish.goal = target;
			++m_skirmish.steps;
			m_skirmish.phaseUntil = now + randomFloat(0.35f, 0.8f);
		}
		else
		{
			// Planned crouch burst, or no safe step at all (corridor, ledge): stand and shoot.
			if (!pause && !m_skirmish.noStepLogged)
			{
				m_skirmish.noStepLogged = true;
				RCBOT_DIAG("[RCBOT2] skirmish no-step userid=%d mode=%s at=(%.0f %.0f %.0f) dist=%.0f reject=%s%s%s%s%s%s hit=%s\n",
					userId, mode, origin.x, origin.y, origin.z, dist,
					(m_skirmish.rejectMask & 1) ? "mesh," : "", (m_skirmish.rejectMask & 2) ? "height," : "",
					(m_skirmish.rejectMask & 4) ? "building," : "", (m_skirmish.rejectMask & 8) ? "hull," : "",
					(m_skirmish.rejectMask & 32) ? "startsolid," : "", (m_skirmish.rejectMask & 16) ? "floor," : "",
					m_skirmish.rejectHit[0] != 0 ? m_skirmish.rejectHit : "-");
			}
			m_skirmish.phaseStarted = now;
			m_skirmish.phase = 2;
			++m_skirmish.pauses;
			const float pauseDur = (pause && isLmg) ? randomFloat(0.9f, 1.5f) :
				(pause ? randomFloat(0.45f, 0.85f) : randomFloat(0.8f, 1.2f));
			m_skirmish.phaseUntil = now + pauseDur;
		}
	}

	const int saved = m_iMoveLookPriority;
	setMoveLookPriority(MOVELOOK_OVERRIDE);
	if (m_skirmish.phase == 1 || m_skirmish.phase == 4)
	{
		// Arrived early: stand until the phase ends instead of jittering on the spot.
		if ((m_skirmish.goal - origin).Length2D() < 24.0f)
		{
			stopMoving();
			m_skirmish.phase = m_skirmish.phase == 4 ? 5 : 3;
		}
		else
			setMoveTo(m_skirmish.goal);
	}
	else if (m_skirmish.phase == 5)
	{
		stopMoving();
		if (m_pButtons != nullptr)
			m_pButtons->duck(0.1f);
	}
	else
	{
		stopMoving();
		const CBotWeapon* curWep = getCurrentWeapon();
		const char* curWepName = (curWep != nullptr && curWep->getWeaponInfo() != nullptr) ?
			curWep->getWeaponInfo()->getWeaponName() : nullptr;
		const bool curIsLmg = EmpiresSkirmishLogic::IsHeavyAutoOrPrecisionRifle(curWepName);
		const bool crouchForRifle = EmpiresSkirmishLogic::ShouldRifleCrouchFire(
			rcbot_empires_rifle_crouch_fire.GetBool(), classId, curIsLmg, dist, true, false);
		if (((m_skirmish.phase == 2 && dist > kCrouchRange) || crouchForRifle) && m_pButtons != nullptr)
			m_pButtons->duck(0.15f);
	}
	setLookAtTask(LOOK_ENEMY);
	setMoveLookPriority(saved);
	return true;
}

// ---------------------------------------------------------------------------------------------
// Step 2: own soldiers near me vs. enemy soldiers I can see.
void CBotEmpires::countEmpiresFightOdds(const Vector& origin, int& allies, int& enemies)
{
	allies = 0;
	enemies = 0;
	if (gpGlobals == nullptr || engine == nullptr || playerinfomanager == nullptr)
		return;
	const int team = getTeam();
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* player = INDEXENT(i);
		if (player == nullptr || player->IsFree() || player == m_pEdict)
			continue;
		IPlayerInfo* info = playerinfomanager->GetPlayerInfo(player);
		if (info == nullptr || !info->IsConnected() || info->IsDead() || info->GetHealth() <= 0 ||
			info->IsObserver() || EmpiresPlayerLifeStateDead(player))
			continue;
		const float d = (CBotGlobals::entityOrigin(player) - origin).Length2D();
		if (info->GetTeamIndex() == team)
		{
			if (d < 1000.0f && EmpiresVehiclePlayerVehicle(this, player) < 0)
				++allies;
		}
		else if (info->GetTeamIndex() >= 2 && d < 1500.0f && isVisible(player) &&
			EmpiresVehiclePlayerVehicle(this, player) < 0)
			++enemies;
	}
}

// Step 3: a close, safely reachable spot the enemy cannot see.
bool CBotEmpires::findEmpiresSkirmishCover(const Vector& origin, edict_t* enemy, const Vector& toEnemy,
	Vector& out) const
{
	const Vector eye = CBotGlobals::entityOrigin(enemy) + Vector(0, 0, 60);
	const Vector away = -toEnemy;
	const Vector side(-toEnemy.y, toEnemy.x, 0.0f);
	const float sideSign = static_cast<float>(m_skirmish.side);
	const Vector dirs[] = {
		side * sideSign, side * -sideSign,
		(away + side * sideSign) * 0.7071f, (away - side * sideSign) * 0.7071f, away };
	// rcbot_empires_threat_map: among the hidden spots of the closest ring take the one with the lowest
	// team-known threat (not into the next enemy's fire); off (< 0) keeps the first hidden spot.
	const int team = CClassInterface::getTeam(m_pEdict);
	const bool useThreat = EmpiresThreatAt(team, origin) >= 0.0f;
	for (const float range : {140.0f, 220.0f, 300.0f})
	{
		bool found = false;
		float bestThreat = 0.0f;
		for (const Vector& dir : dirs)
		{
			Vector spot;
			if (!empiresSkirmishSpotSafe(origin, origin + dir * range, enemy, spot))
				continue;
			// Hidden at standing chest height from the enemy's eyes.
			if (CBotGlobals::isVisible(enemy, eye, spot + Vector(0, 0, 48)))
				continue;
			if (!useThreat)
			{
				out = spot;
				return true;
			}
			const float t = EmpiresThreatAt(team, spot);
			if (!found || t < bestThreat)
			{
				out = spot;
				bestThreat = t;
				found = true;
			}
		}
		if (found)
			return true;
	}
	return false;
}

// ---------------------------------------------------------------------------------------------
// Step 5: call the enemy out like a player would (Empires spot quick command: minimap mark and
// voice), only for a group or a close enemy, at most once per team per minute and per bot every 3 min.
namespace
{
float s_nextTeamCallout[4] = {};
float s_nextTeamBinocular[4] = {};
EmpiresHumanFeel::TacticalCalloutGate s_tacticalGate[4];
}

bool EmpiresTryTacticalCallout(int team, EmpiresHumanFeel::CalloutKind kind, float now)
{
	if (!rcbot_empires_tactical_callouts.GetBool() || team < 0 || team >= 4)
		return false;
	// Map change resets curtime to 0: clear stale deadlines automatically.
	if (now < s_tacticalGate[team].teamNextAt - 180.0f)
		s_tacticalGate[team].reset();
	return s_tacticalGate[team].tryConsume(now, kind, 45.0f, 90.0f);
}

void CBotEmpires::calloutEmpiresEnemy(edict_t* enemy)
{
	if (!rcbot_empires_callouts.GetBool() || helpers == nullptr || gpGlobals == nullptr || enemy == nullptr)
		return;
	const int team = getTeam();
	const float now = gpGlobals->curtime;
	if (team < 0 || team >= 4)
		return;
	bool alreadySpotted = false;
	if (readEmpiresEntityBoolProperty(enemy, "m_bSpotted", alreadySpotted) && alreadySpotted)
		return;
	// TODO 8.6: call out an unspotted enemy tank/APC within 2500 HU via the throttled tactical gate.
	const int enemyVeh = EmpiresVehiclePlayerVehicle(this, enemy);
	if (enemyVeh > 0 && distanceFrom(enemy) <= 2500.0f &&
		EmpiresTryTacticalCallout(team, EmpiresHumanFeel::CalloutKind::HEAVY_ARMOR, now))
	{
		s_nextTeamCallout[team] = (std::max)(s_nextTeamCallout[team], now + 45.0f);
		m_footCombat.nextCallout = now + 120.0f;
		helpers->ClientCommand(m_pEdict, "emp_menu_quickcmd 2 0\n");
		RCBOT_DIAG("[RCBOT2] callout userid=%d kind=heavy-armor enemy_userid=%d veh=%d dist=%.0f\n",
			engine->GetPlayerUserId(m_pEdict), engine->GetPlayerUserId(enemy), enemyVeh, distanceFrom(enemy));
		return;
	}
	if (now < s_nextTeamCallout[team] || now < m_footCombat.nextCallout)
		return;
	// Only calls that matter (user 23.11.: constant callouts get annoying): a group of enemies,
	// or one that is close to us; otherwise stay quiet.
	int allies = 0, enemies = 0;
	countEmpiresFightOdds(getOrigin(), allies, enemies);
	if (enemies < 2 && distanceFrom(enemy) > 800.0f)
		return;
	s_nextTeamCallout[team] = now + 60.0f;
	m_footCombat.nextCallout = now + 180.0f;
	helpers->ClientCommand(m_pEdict, "emp_menu_quickcmd 2 0\n");
	RCBOT_DIAG("[RCBOT2] callout userid=%d kind=enemy-spotted enemy_userid=%d dist=%.0f\n",
		engine->GetPlayerUserId(m_pEdict), engine->GetPlayerUserId(enemy), distanceFrom(enemy));
}

// ---------------------------------------------------------------------------------------------
// Step 1: a team-wide board of current fights. A bot in a fight posts its enemy's position; free
// infantry nearby walks there instead of to its own far goal (max 2 helpers per contact).
namespace
{
struct FightContact
{
	Vector pos;
	float updated = -1000.0f;
	int helpers = 0;
	int id = 0;
};
constexpr int kContacts = 6;
constexpr float kContactTtl = 15.0f;
constexpr float kJoinRadius = 2000.0f;
constexpr float kJoinArrive = 450.0f;
constexpr int kMaxHelpers = 2;
FightContact s_contacts[4][kContacts];
int s_nextContactId = 1;
} // namespace

void CBotEmpires::postEmpiresContact(const Vector& enemyPos)
{
	if (!rcbot_empires_join_fight.GetBool() || gpGlobals == nullptr)
		return;
	const int team = getTeam();
	const float now = gpGlobals->curtime;
	if (team < 0 || team >= 4 || now < m_joinFight.nextContactPost)
		return;
	m_joinFight.nextContactPost = now + 1.0f;
	FightContact* oldest = &s_contacts[team][0];
	for (FightContact& c : s_contacts[team])
	{
		if (now - c.updated < kContactTtl && (c.pos - enemyPos).Length2D() < 700.0f)
		{
			c.pos = enemyPos;
			c.updated = now;
			return;
		}
		if (c.updated < oldest->updated)
			oldest = &c;
	}
	oldest->pos = enemyPos;
	oldest->updated = now;
	oldest->helpers = 0;
	oldest->id = s_nextContactId++;
}

// TODO 18: ordered infantry without a visible enemy glances toward a teammate's fresh fight contact
// within 1500 HU so nearby squadmates turn toward the enemy squad and enter skirmish together.
bool CBotEmpires::alertEmpiresNearbyContact()
{
	if (!rcbot_empires_skirmish_squad_alert.GetBool() || gpGlobals == nullptr || engine == nullptr ||
		m_skirmish.active || hasSomeConditions(CONDITION_SEE_CUR_ENEMY) ||
		EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return false;
	const int team = getTeam();
	if (team < 0 || team >= 4)
		return false;
	const float now = gpGlobals->curtime;
	const Vector origin = getOrigin();
	const FightContact* best = nullptr;
	float bestDist = 1500.0f;
	for (const FightContact& c : s_contacts[team])
	{
		if (c.id == 0 || now - c.updated > 3.0f)
			continue;
		const float d = (c.pos - origin).Length2D();
		if (d >= 150.0f && d < bestDist)
		{
			best = &c;
			bestDist = d;
		}
	}
	if (best == nullptr)
		return false;
	setLookVector(best->pos + Vector(0.0f, 0.0f, 48.0f));
	setLookAtTask(LOOK_VECTOR);
	return true;
}

void CBotEmpires::endEmpiresJoinFight(const char* reason)
{
	if (m_joinFight.contactId == 0)
		return;
	const int team = getTeam();
	if (team >= 0 && team < 4)
	{
		for (FightContact& c : s_contacts[team])
		{
			if (c.id == m_joinFight.contactId && c.helpers > 0)
				--c.helpers;
		}
	}
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	RCBOT_DIAG("[RCBOT2] join-fight end userid=%d contact=%d reason=%s secs=%.1f dist=%.0f\n",
		engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, m_joinFight.contactId, reason,
		now - m_joinFight.started, (m_joinFight.goal - getOrigin()).Length2D());
	m_joinFight.contactId = 0;
	cancelNavigationAttempt("join-fight-end");
}

bool CBotEmpires::handleEmpiresJoinFight()
{
	if (!rcbot_empires_join_fight.GetBool() || gpGlobals == nullptr || engine == nullptr ||
		m_pSchedules == nullptr)
	{
		endEmpiresJoinFight("off");
		return false;
	}
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	if (team < 0 || team >= 4)
		return false;
	// Engineers keep building/healing; capturers keep their flag; EngiBots stay home.
	if (getDesiredClass() == EMP_CLASS_ENGINEER || EmpiresIsEngibot(m_pEdict) ||
		m_capture.approachIssued)
	{
		endEmpiresJoinFight("busy");
		return false;
	}
	const Vector origin = getOrigin();
	const int userId = engine->GetPlayerUserId(m_pEdict);

	if (m_joinFight.contactId != 0)
	{
		FightContact* contact = nullptr;
		for (FightContact& c : s_contacts[team])
			if (c.id == m_joinFight.contactId)
				contact = &c;
		if (contact == nullptr || now - contact->updated > kContactTtl)
		{
			endEmpiresJoinFight("contact-over");
			return false;
		}
		const float dist = (contact->pos - origin).Length2D();
		if (dist < kJoinArrive)
		{
			endEmpiresJoinFight("arrived");
			return false;
		}
		if (dist < m_joinFight.bestDist - 100.0f)
		{
			m_joinFight.bestDist = dist;
			m_joinFight.progressAt = now;
		}
		else if (now - m_joinFight.progressAt > 8.0f)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=join-fight stage=1 reason=no-progress userid=%d contact=%d dist=%.0f\n",
				userId, m_joinFight.contactId, dist);
			m_joinFight.skipId = m_joinFight.contactId;
			endEmpiresJoinFight("no-progress");
			return false;
		}
		// Replan when the fight moved or the route ended.
		const bool idle = m_pSchedules->isEmpty() && !m_navigationIntent.active;
		if (now >= m_joinFight.nextNav && (idle || (contact->pos - m_joinFight.goal).Length2D() > 400.0f))
		{
			m_joinFight.nextNav = now + 2.0f;
			m_joinFight.goal = contact->pos;
			cancelNavigationAttempt("join-fight");
			m_pSchedules->freeMemory();
			if (!requestNavigation(m_joinFight.goal, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			{
				m_joinFight.skipId = m_joinFight.contactId;
				endEmpiresJoinFight("no-route");
				return false;
			}
		}
		return true;
	}

	if (now < m_joinFight.nextSearch)
		return false;
	m_joinFight.nextSearch = now + 1.0f;
	FightContact* best = nullptr;
	float bestDist = kJoinRadius;
	for (FightContact& c : s_contacts[team])
	{
		if (now - c.updated > 6.0f || c.helpers >= kMaxHelpers || c.id == m_joinFight.skipId)
			continue;
		const float d = (c.pos - origin).Length2D();
		if (d > kJoinArrive * 1.5f && d < bestDist)
		{
			best = &c;
			bestDist = d;
		}
	}
	if (best == nullptr)
		return false;
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "join-fight", 0.0f);
	cancelNavigationAttempt("join-fight");
	m_pSchedules->freeMemory();
	if (!requestNavigation(best->pos, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
	{
		m_joinFight.skipId = best->id;
		return false;
	}
	++best->helpers;
	m_joinFight.contactId = best->id;
	m_joinFight.goal = best->pos;
	m_joinFight.started = m_joinFight.progressAt = now;
	m_joinFight.bestDist = bestDist;
	m_joinFight.nextNav = now + 2.0f;
	RCBOT_DIAG("[RCBOT2] join-fight start userid=%d contact=%d dist=%.0f helpers=%d at=(%.0f %.0f %.0f)\n",
		userId, best->id, bestDist, best->helpers, best->pos.x, best->pos.y, best->pos.z);
	return true;
}

void CBotEmpires::resetEmpiresSkirmishState(bool mapChange)
{
	if (mapChange)
	{
		// Times and positions belong to the old map; curtime starts again at 0.
		for (auto& team : s_contacts)
			for (FightContact& c : team)
				c = FightContact();
		for (float& t : s_nextTeamCallout)
			t = 0.0f;
		for (float& t : s_nextTeamBinocular)
			t = 0.0f;
		for (EmpiresTeamDirector::NearDeathRing& r : s_nearDeaths)
			r = EmpiresTeamDirector::NearDeathRing();
	}
	m_shaken.active = false;
	m_shaken.until = 0.0f;
	m_shaken.next = 0.0f;
	m_shaken.after = -1.0e9f;
	m_skirmish.active = false;
	m_skirmish.pausedOrder = false;
	m_skirmish.progressAt = 0.0f;
	m_skirmish.lastEnemyHp = -1;
	m_skirmish.lastPolledHurtAt = -100.0f;
	m_skirmish.enemy = nullptr;
	m_skirmish.phase = 0;
	m_skirmish.disabledUntil = 0.0f;
	m_skirmish.tick = 0.0f;
	m_skirmish.contactCoverCooldownUntil = 0.0f;
	m_skirmish.oddsAt = 0.0f;
	m_footCombat.nextCallout = 0.0f;
	m_footCombat.nextBinocularSpot = 0.0f;
	m_joinFight.nextContactPost = 0.0f;
	m_joinFight.contactId = 0;
	m_joinFight.skipId = 0;
	m_joinFight.nextNav = 0.0f;
	m_joinFight.nextSearch = 0.0f;
	m_infantryGrenade = EmpiresInfantryGrenadeState();
	resetEmpiresLookState();
}

// ---------------------------------------------------------------------------------------------
// Step 6: class roles in a fight.

// The teammate on foot closest to the enemy (within 1500) who can see him.
bool CBotEmpires::findEmpiresFrontAlly(edict_t* enemy, const Vector& enemyPos, Vector& allyPos, float& allyDist) const
{
	if (gpGlobals == nullptr || playerinfomanager == nullptr)
		return false;
	const int team = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetTeamIndex() : -1;
	bool found = false;
	allyDist = 1500.0f;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* player = INDEXENT(i);
		if (player == nullptr || player->IsFree() || player == m_pEdict)
			continue;
		IPlayerInfo* info = playerinfomanager->GetPlayerInfo(player);
		if (info == nullptr || !info->IsConnected() || info->IsDead() || info->GetHealth() <= 0 ||
			info->IsObserver() || info->GetTeamIndex() != team || EmpiresPlayerLifeStateDead(player))
			continue;
		const Vector pos = CBotGlobals::entityOrigin(player);
		const float d = (pos - enemyPos).Length2D();
		if (d >= allyDist || EmpiresVehiclePlayerVehicle(this, player) >= 0)
			continue;
		if (enemy != nullptr && !CBotGlobals::isVisible(player, pos + Vector(0, 0, 64), enemy))
			continue;
		allyDist = d;
		allyPos = pos;
		found = true;
	}
	return found;
}

void CBotEmpires::trackEmpiresRocketShot(float now)
{
	if (m_rpg.shotVehicle > 0 && now >= m_rpg.shotCheck)
	{
		edict_t* v = INDEXENT(m_rpg.shotVehicle);
		float after = -1.0f;
		const bool read = v != nullptr && !v->IsFree() && EmpiresVehicleDamageTotal(v, after);
		RCBOT_DIAG("[RCBOT2] rpg-shot userid=%d vehicle=%d dist=%.0f before=%.0f after=%.0f gone=%d hit=%d\n",
			engine->GetPlayerUserId(m_pEdict), m_rpg.shotVehicle, m_rpg.shotDist, m_rpg.shotBefore, after,
			read ? 0 : 1, (!read || after < m_rpg.shotBefore - 1.0f) ? 1 : 0);
		m_rpg.shotVehicle = 0;
	}
	CBotWeapon* w = getCurrentWeapon();
	if (w == nullptr || (w->getID() != 13 && w->getID() != 27))
	{
		m_rpg.lastCount = -1;
		return;
	}
	const int count = (std::max)(0, w->getClip1(this)) + (std::max)(0, w->getAmmo(this));
	const bool fired = m_rpg.lastCount >= 0 && count < m_rpg.lastCount;
	m_rpg.lastCount = count;
	if (fired && rcbot_empires_rpg_guide.GetBool())
	{
		edict_t* target = m_pEnemy.get();
		if (target == nullptr || !CBotGlobals::entityIsValid(target))
			target = m_turretAttack.rocketTarget.get();
		if (target != nullptr && CBotGlobals::entityIsValid(target))
		{
			// If the enemy is a seated driver, lock onto the vehicle itself so guidance tracks the
			// hull center and survives driver ejection/death mid-flight.
			const int targetIndex = engine->IndexOfEdict(target);
			if (targetIndex > 0 && targetIndex <= gpGlobals->maxClients)
			{
				const int vehIdx = EmpiresVehiclePlayerVehicle(this, target);
				edict_t* vehEdict = vehIdx > 0 ? INDEXENT(vehIdx) : nullptr;
				if (vehEdict != nullptr && !vehEdict->IsFree() && EmpiresVehicleAlive(this, vehEdict))
					target = vehEdict;
			}
			// TODO 65: Scale guided RPG flight-hold with target distance & closing speed (up to 6 s
			// for moving vehicles) so long/retreating shots stay guided until impact.
			const char* tCls = target->GetClassName();
			const bool targetIsVehicle = tCls != nullptr &&
				(std::strcmp(tCls, "emp_vehicle") == 0 ||
				 std::strcmp(tCls, "emp_nf_commander") == 0 ||
				 std::strcmp(tCls, "emp_imp_commander") == 0);
			const float dist = (CBotGlobals::entityOrigin(target) - getOrigin()).Length();
			const float holdSec = EmpiresSkirmishLogic::ComputeRpgGuideDurationSec(dist, targetIsVehicle);
			m_rpg.guideUntil = now + holdSec;
			m_rpg.guideTarget = target;
			RCBOT_DIAG("[RCBOT2] rpg-guide start userid=%d target=%d dist=%.0f hold=%.1f\n", engine->GetPlayerUserId(m_pEdict),
				engine->IndexOfEdict(target), dist, m_rpg.guideUntil - now);
		}
	}
	if (!fired || m_rpg.shotVehicle > 0)
		return;
	edict_t* enemy = m_pEnemy.get();
	if (enemy == nullptr || !CBotGlobals::entityIsValid(enemy))
		enemy = m_turretAttack.rocketTarget.get();
	if (enemy == nullptr || !CBotGlobals::entityIsValid(enemy))
		return;
	const int enemyIndex = engine->IndexOfEdict(enemy);
	int vehicle = -1;
	if (enemyIndex > 0 && enemyIndex <= gpGlobals->maxClients)
		vehicle = EmpiresVehiclePlayerVehicle(this, enemy);
	else
		vehicle = enemyIndex;
	edict_t* v = vehicle > 0 ? INDEXENT(vehicle) : nullptr;
	float before = 0.0f;
	if (v == nullptr || !EmpiresVehicleDamageTotal(v, before))
		return;
	// Beyond the RPG range (3500) the drop is no aimed shot at it (respawn, weapon swap).
	const float dist = (CBotGlobals::entityOrigin(v) - getOrigin()).Length2D();
	if (dist > 3500.0f)
		return;
	m_rpg.shotVehicle = vehicle;
	m_rpg.shotBefore = before;
	m_rpg.shotDist = dist;
	m_rpg.shotCheck = now + (std::max)(3.0f, EmpiresSkirmishLogic::ComputeRpgGuideDurationSec(dist, true) + 0.4f);
}

bool CBotEmpires::empiresHasRocket() const
{
	if (m_pWeapons == nullptr)
		return false;
	// weapon_emp_nf_rpg / weapon_emp_imp_rpg (EMPWeaps ids 13 and 27).
	for (const int id : {13, 27})
	{
		CWeapon* info = CWeapons::getWeapon(id);
		CBotWeapon* weapon = info != nullptr ? m_pWeapons->getWeapon(info) : nullptr;
		if (weapon != nullptr && weapon->hasWeapon() && !weapon->outOfAmmo(this))
			return true;
	}
	return false;
}

// A scout that sees an unspotted enemy far away stops and spots him with the binoculars (the
// existing select/aim/attack action), so the team sees him on the map. Per bot every 45 s, per
// team every 20 s, never with another enemy close.
bool CBotEmpires::handleEmpiresScoutBinoculars()
{
	if (isEmpiresScoutBinocularActionActive())
	{
		const int saved = m_iMoveLookPriority;
		setMoveLookPriority(MOVELOOK_OVERRIDE);
		stopMoving();
		setMoveLookPriority(saved);
		return true;
	}
	if (!rcbot_empires_scout_binoculars.GetBool() || gpGlobals == nullptr || engine == nullptr ||
		playerinfomanager == nullptr || m_skirmish.active || m_pPlayerInfo == nullptr ||
		m_hurtCover.coverScheduleActive || hasActiveHumanCommanderOrder())
		return false;
	const float now = gpGlobals->curtime;
	if (now < m_footCombat.nextBinocularSpot)
		return false;
	edict_t* enemy = m_pEnemy.get();
	if (enemy == nullptr || !hasSomeConditions(CONDITION_SEE_CUR_ENEMY) ||
		hasSomeConditions(CONDITION_ENEMY_DEAD) || !CBotGlobals::entityIsValid(enemy) ||
		!CBotGlobals::entityIsAlive(enemy) || !isEnemy(enemy, false) || !isVisible(enemy))
		return false;
	const int enemyIndex = engine->IndexOfEdict(enemy);
	if (enemyIndex <= 0 || enemyIndex > gpGlobals->maxClients)
		return false;
	int classId = -1;
	bool desired = false, desiredKnown = false;
	const char* prop = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, desired, desiredKnown, prop) || classId != EMP_CLASS_SCOUT)
		return false;
	const Vector origin = getOrigin();
	const float dist = (CBotGlobals::entityOrigin(enemy) - origin).Length2D();
	if (dist < 1000.0f || dist > 4000.0f || getHealthPercent() < 0.5f)
		return false;
	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team < 0 || team >= 4 || now < s_nextTeamBinocular[team])
		return false;
	// Already spotted (players: m_VisibilityState 3, see maybeSpotEmpiresEnemy).
	int visibilityState = 0;
	if (readEmpiresEntityIntProperty(enemy, "m_VisibilityState", visibilityState) && visibilityState == 3)
		return false;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* player = INDEXENT(i);
		if (player == nullptr || player->IsFree() || player == enemy)
			continue;
		IPlayerInfo* info = playerinfomanager->GetPlayerInfo(player);
		if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsObserver() ||
			info->GetTeamIndex() < 2 || info->GetTeamIndex() == team)
			continue;
		if ((CBotGlobals::entityOrigin(player) - origin).Length2D() < 900.0f && isVisible(player))
			return false;
	}
	if (!requestEmpiresScoutBinocularTarget(enemy, false))
	{
		m_footCombat.nextBinocularSpot = now + 10.0f;
		return false;
	}
	m_footCombat.nextBinocularSpot = now + 45.0f;
	s_nextTeamBinocular[team] = now + 20.0f;
	RCBOT_DIAG("[RCBOT2] scout-binoculars start userid=%d target_userid=%d dist=%.0f\n",
		engine->GetPlayerUserId(m_pEdict), engine->GetPlayerUserId(enemy), dist);
	// Stand while spotting; the approach resumes afterwards.
	if (m_footCombat.approachTaskIssued)
	{
		m_footCombat.approachTaskIssued = false;
		m_footCombat.approachTarget = nullptr;
		if (m_pSchedules != nullptr)
			m_pSchedules->freeMemory();
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();
	}
	cancelNavigationAttempt("binoculars");
	const int saved = m_iMoveLookPriority;
	setMoveLookPriority(MOVELOOK_OVERRIDE);
	stopMoving();
	setMoveLookPriority(saved);
	return true;
}

// Calm idle look. The generic LOOK_AROUND (bot.cpp) picks a random point within 128 units of
// the bot's own eye every 2-3 s: any yaw, often down or behind, so standing bots (refinery
// hold, waiting) kept whipping their view around (user 23.11.: "sinnlos hin und her schauen").
void CBotEmpires::getLookAtVector()
{
	pickEmpiresLookVector();
	faceEmpiresWalkDirection();
}

void CBotEmpires::pickEmpiresLookVector()
{
	if (resolveEmpiresRealisticLookVector())
		return;
	// A walking bot (LOOK_WAYPOINT) looked 5 s toward every enemy a teammate reported, so in a
	// big match most bots ran sideways (human test 26.11.). A report still drives the approach;
	// the view only follows the bot's own sightings. Hide the report from the generic branch.
	if (m_iLookTask == LOOK_WAYPOINT && m_footCombat.lastEnemyReported &&
		rcbot_empires_move_look_own_sight.GetBool())
	{
		const float savedSeen = m_fLastSeeEnemy;
		m_fLastSeeEnemy = -1000.0f;
		CBot::getLookAtVector();
		m_fLastSeeEnemy = savedSeen;
		return;
	}
	if (m_iLookTask != LOOK_AROUND || !rcbot_empires_calm_look.GetBool() || engine == nullptr)
	{
		CBot::getLookAtVector();
		return;
	}
	const float now = engine->Time();
	if (m_fLookAroundTime < now)
	{
		const Vector eye = getEyePosition();
		if (m_pLastEnemy.get() != nullptr && now - m_fLastSeeEnemy < 20.0f)
			m_vLookAroundOffset = Vector(m_vLastSeeEnemy.x, m_vLastSeeEnemy.y, m_vLastSeeEnemy.z + 48.0f);
		else
		{
			const QAngle level(0.0f, m_vViewAngles.y + randomFloat(-30.0f, 30.0f), 0.0f);
			Vector forward;
			AngleVectors(level, &forward);
			m_vLookAroundOffset = eye + forward * 512.0f;
		}
		m_fLookAroundTime = now + randomFloat(3.0f, 5.0f);
		++m_look.calmPicks;
		const Vector to = m_vLookAroundOffset - eye;
		const float turn = std::fabs(AngleNormalize(RAD2DEG(std::atan2(to.y, to.x)) - m_vViewAngles.y));
		if (m_pLastEnemy.get() != nullptr && now - m_fLastSeeEnemy < 20.0f)
			++m_look.calmEnemy;
		else
			m_look.calmMaxTurn = (std::max)(m_look.calmMaxTurn, turn);
		if (now >= m_look.calmLogAt)
		{
			RCBOT_DIAG("[RCBOT2] calm-look userid=%d picks=%d enemy=%d max_level_turn=%.0f\n",
				engine->GetPlayerUserId(m_pEdict), m_look.calmPicks, m_look.calmEnemy, m_look.calmMaxTurn);
			m_look.calmPicks = m_look.calmEnemy = 0;
			m_look.calmMaxTurn = 0.0f;
			m_look.calmLogAt = now + 30.0f;
		}
	}
	setLookAt(m_vLookAroundOffset);
}

// ---------------------------------------------------------------------------------------------
// TODO 8.2 self-preservation: two teammates killed by the enemy within 8 s and 600 HU of a bot make it
// take cover or fall back for a few seconds instead of walking on into the same fire. In a fight the
// skirmish treats it like being outnumbered (back off, break the sight); otherwise the bot walks
// 300-450 HU away from the killer, preferably to a spot he cannot see, and crouches there.
namespace
{
void NoteNearDeath(int team, const Vector& at, const Vector& threat, int victimUserId, int killerUserId)
{
	if (gpGlobals == nullptr || team < 2 || team > 3)
		return;
	const float a[3] = { at.x, at.y, at.z };
	const float t[3] = { threat.x, threat.y, threat.z };
	EmpiresTeamDirector::RecordNearDeath(s_nearDeaths[team], a, t, gpGlobals->curtime);
	RCBOT_DIAG("[RCBOT2] shaken death team=%d victim=%d killer=%d pos=(%.0f %.0f %.0f) threat=(%.0f %.0f %.0f)\n",
		team, victimUserId, killerUserId, at.x, at.y, at.z, threat.x, threat.y, threat.z);
}
}

void EmpiresNoteFriendlyDeath(edict_t* victim, edict_t* attacker)
{
	if (!rcbot_empires_self_preservation.GetBool() || engine == nullptr || gpGlobals == nullptr ||
		victim == nullptr || attacker == nullptr || victim == attacker)
		return;
	const int killer = engine->IndexOfEdict(attacker);
	if (killer <= 0 || killer > gpGlobals->maxClients)
		return; // world, turret, prop: no soldier to fear at a spot (turrets have their own handling)
	const int team = CClassInterface::getTeam(victim);
	const int killerTeam = CClassInterface::getTeam(attacker);
	if (team < 2 || team > 3 || killerTeam < 2 || killerTeam > 3 || killerTeam == team)
		return;
	NoteNearDeath(team, CBotGlobals::entityOrigin(victim), CBotGlobals::entityOrigin(attacker),
		engine->GetPlayerUserId(victim), engine->GetPlayerUserId(attacker));
}

void EmpiresInjectNearDeath(int team, const Vector& at, const Vector& threat)
{
	NoteNearDeath(team, at, threat, -1, -1);
}

bool CBotEmpires::empiresShaken(float now)
{
	if (!rcbot_empires_self_preservation.GetBool())
		return false;
	if (now < m_shaken.until)
		return true;
	const int team = getTeam();
	if (now < m_shaken.next || team < 2 || team > 3 || engine == nullptr)
		return false;
	const Vector origin = getOrigin();
	const float me[3] = { origin.x, origin.y, origin.z };
	float newest = 0.0f, threat[3];
	const int deaths = EmpiresTeamDirector::CountNearDeaths(s_nearDeaths[team], me, now, m_shaken.after, newest, threat);
	if (deaths < EmpiresTeamDirector::kShakenDeaths)
		return false;
	m_shaken.after = newest;
	m_shaken.started = now;
	m_shaken.until = now + kShakenSeconds;
	m_shaken.next = now + kShakenCooldown;
	m_shaken.threat = Vector(threat[0], threat[1], threat[2]);
	m_shaken.start = origin;
	m_shaken.hasGoal = false;
	m_shaken.stage = 0;
	RCBOT_DIAG("[RCBOT2] shaken start userid=%d deaths=%d at=(%.0f %.0f %.0f) threat=(%.0f %.0f %.0f) threat_dist=%.0f fight=%d\n",
		engine->GetPlayerUserId(m_pEdict), deaths, origin.x, origin.y, origin.z, threat[0], threat[1], threat[2],
		(m_shaken.threat - origin).Length2D(), m_skirmish.active ? 1 : 0);
	return true;
}

bool CBotEmpires::pickEmpiresShakenSpot(const Vector& origin, bool avoidCurrent, Vector& out) const
{
	Vector away = origin - m_shaken.threat;
	away.z = 0.0f;
	if (away.Length2D() < 1.0f)
		away = Vector(1.0f, 0.0f, 0.0f);
	away.NormalizeInPlace();
	const Vector side(-away.y, away.x, 0.0f);
	const float s = randomInt(0, 1) == 0 ? -1.0f : 1.0f;
	const Vector dirs[] = { away, (away + side * s) * 0.7071f, (away - side * s) * 0.7071f, side * s, side * -s };
	const Vector eye = m_shaken.threat + Vector(0, 0, 60);
	// First a spot the killer cannot see, then any safe spot farther from him.
	for (int pass = 0; pass < 2; ++pass)
	{
		for (const float range : {300.0f, 450.0f, 200.0f})
		{
			for (const Vector& dir : dirs)
			{
				Vector spot;
				if (!empiresSkirmishSpotSafe(origin, origin + dir * range, nullptr, spot))
					continue;
				if (avoidCurrent && (spot - m_shaken.goal).Length2D() < 120.0f)
					continue;
				if (pass == 0 && CBotGlobals::isVisible(m_pEdict, eye, spot + Vector(0, 0, 48)))
					continue;
				out = spot;
				return true;
			}
		}
	}
	return false;
}

void CBotEmpires::endEmpiresShaken(const char* reason)
{
	if (!m_shaken.active)
		return;
	m_shaken.active = false;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	RCBOT_DIAG("[RCBOT2] shaken end userid=%d reason=%s secs=%.1f moved=%.0f threat_dist=%.0f stage=%d\n",
		engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, reason, now - m_shaken.started,
		(getOrigin() - m_shaken.start).Length2D(), (m_shaken.threat - getOrigin()).Length2D(), m_shaken.stage);
}

bool CBotEmpires::handleEmpiresShaken()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pSchedules == nullptr)
		return false;
	const float now = gpGlobals->curtime;
	if (!empiresShaken(now))
	{
		endEmpiresShaken("time");
		return false;
	}
	// A fight in the weapon band handles it (skirmish backs off); busy actions finish first.
	if (m_skirmish.active || EmpiresIsEngibot(m_pEdict) || m_ammoCrate.stage != 0 ||
		m_buildingAttack.mode != 0 || lawlietBlocksWeapons() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
	{
		endEmpiresShaken(m_skirmish.active ? "fight" : "busy");
		return false;
	}
	const Vector origin = getOrigin();
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if (!m_shaken.active)
	{
		m_shaken.active = true;
		takeEmpiresMovement("shaken");
		Vector spot;
		if (pickEmpiresShakenSpot(origin, false, spot))
		{
			m_shaken.goal = spot;
			m_shaken.hasGoal = true;
			m_shaken.goalSet = now;
			RCBOT_DIAG("[RCBOT2] shaken fall-back userid=%d at=(%.0f %.0f %.0f) spot=(%.0f %.0f %.0f) hidden=%d\n",
				userId, origin.x, origin.y, origin.z, spot.x, spot.y, spot.z,
				CBotGlobals::isVisible(m_pEdict, m_shaken.threat + Vector(0, 0, 60), spot + Vector(0, 0, 48)) ? 0 : 1);
		}
		else
		{
			m_shaken.stage = 2;
			RCBOT_DIAG("[RCBOT2] shaken no-spot userid=%d at=(%.0f %.0f %.0f) reject=%d\n", userId, origin.x, origin.y,
				origin.z, m_skirmish.rejectMask);
		}
	}
	// Local progress check: blocked on the way -> another spot -> crouch where we are.
	if (m_shaken.hasGoal && m_shaken.stage < 2 && now - m_shaken.goalSet > kShakenProgress &&
		m_vVelocity.Length2D() < kMinStepSpeed && (m_shaken.goal - origin).Length2D() > 32.0f)
	{
		Vector spot;
		if (m_shaken.stage == 0 && pickEmpiresShakenSpot(origin, true, spot))
		{
			m_shaken.stage = 1;
			m_shaken.goal = spot;
			m_shaken.goalSet = now;
			RCBOT_DIAG("[RCBOT2] stall-escalate who=shaken stage=1 reason=blocked userid=%d at=(%.0f %.0f %.0f) spot=(%.0f %.0f %.0f)\n",
				userId, origin.x, origin.y, origin.z, spot.x, spot.y, spot.z);
		}
		else
		{
			m_shaken.stage = 2;
			RCBOT_DIAG("[RCBOT2] stall-escalate who=shaken stage=2 reason=blocked userid=%d at=(%.0f %.0f %.0f)\n",
				userId, origin.x, origin.y, origin.z);
		}
	}

	const int saved = m_iMoveLookPriority;
	setMoveLookPriority(MOVELOOK_OVERRIDE);
	if (m_shaken.hasGoal && m_shaken.stage < 2 && (m_shaken.goal - origin).Length2D() > 24.0f)
		setMoveTo(m_shaken.goal);
	else
	{
		stopMoving();
		if (m_pButtons != nullptr)
			m_pButtons->duck(0.1f);
	}
	edict_t* enemy = m_pEnemy.get();
	if (enemy != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && CBotGlobals::entityIsAlive(enemy))
		setLookAtTask(LOOK_ENEMY);
	else
	{
		setLookVector(m_shaken.threat + Vector(0, 0, 48));
		setLookAtTask(LOOK_VECTOR);
	}
	setMoveLookPriority(saved);
	return true;
}

// TODO 33 (user 29.11.): the guided RPG only steers while primary fire is held until impact; a weapon switch or a
// look away lets it fly on unguided. During the flight keep the button, the RPG and the view on the target.
void CBotEmpires::beforePlayerCommand()
{
	if (gpGlobals == nullptr)
		return;
	const float now = gpGlobals->curtime;
	// TODO 3.25 (AP 6): Brief Rifleman HE frag grenade lob against clusters or cover-ducked targets.
	if (m_infantryGrenade.throwUntil > 0.0f)
	{
		if (now >= m_infantryGrenade.throwUntil || !isAlive() || m_infantryGrenade.weaponName == nullptr)
		{
			m_infantryGrenade.throwUntil = 0.0f;
			m_infantryGrenade.releaseAt = 0.0f;
			m_infantryGrenade.weaponName = nullptr;
		}
		else
		{
			const Vector toTgt = m_infantryGrenade.target - getEyePosition();
			const float horiz = toTgt.Length2D();
			const Vector lobAim = m_infantryGrenade.target + Vector(0.0f, 0.0f, (std::min)(220.0f, horiz * 0.24f));
			QAngle angles;
			VectorAngles(lobAim - getEyePosition(), angles);
			angles.x = EmpiresSkirmishLogic::ClampInfantryGrenadePitchDeg(angles.x);
			angles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(angles.y);
			angles.z = 0.0f;
			m_vViewAngles = angles;
			CBotWeapon* curWep = getCurrentWeapon();
			const bool holdingHe = curWep != nullptr && curWep->getWeaponInfo() != nullptr &&
				curWep->getWeaponInfo()->getWeaponName() != nullptr &&
				std::strcmp(curWep->getWeaponInfo()->getWeaponName(), m_infantryGrenade.weaponName) == 0;
			if (!holdingHe)
			{
				selectWeaponName(m_infantryGrenade.weaponName);
			}
			else if (now >= m_infantryGrenade.releaseAt)
			{
				m_iButtons |= IN_ATTACK;
				m_iSelectWeapon = 0;
			}
			return;
		}
	}
	if (m_rpg.guideUntil > 0.0f)
	{
		edict_t* target = m_rpg.guideTarget.get();
		CBotWeapon* w = getCurrentWeapon();
		const bool rpgInHand = w != nullptr && (w->getID() == 13 || w->getID() == 27);
		const int index = target != nullptr ? engine->IndexOfEdict(target) : -1;
		const bool player = index > 0 && index <= gpGlobals->maxClients;
		const bool targetOk = target != nullptr && CBotGlobals::entityIsValid(target) &&
			(player ? CBotGlobals::entityIsAlive(target) :
				(EmpiresVehicleAlive(this, target) || CBotGlobals::entityIsAlive(target)));
		if (now >= m_rpg.guideUntil || !isAlive() || !rpgInHand || !targetOk)
		{
			RCBOT_DIAG("[RCBOT2] rpg-guide end userid=%d reason=%s\n", engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
				now >= m_rpg.guideUntil ? "time" : (!isAlive() ? "dead" : (!rpgInHand ? "weapon" : "target")));
			m_rpg.guideUntil = 0.0f;
			m_rpg.guideTarget = nullptr;
		}
		else
		{
			const Vector aim = player
				? (CBotGlobals::entityOrigin(target) + Vector(0.0f, 0.0f, 40.0f))
				: CBotGlobals::worldCenter(target);
			QAngle angles;
			VectorAngles(aim - getEyePosition(), angles);
			angles.x = EmpiresActionArbitration::NormalizePitchDeg(angles.x);
			angles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(angles.y);
			angles.z = 0.0f;
			m_vViewAngles = angles;
			// TODO 65: Keep turret/building RPG aim synced with live beam-rider guidance so
			// alterOutgoingUserCmd() never overwrites live tracking back to stale launch angles.
			if (m_turretAttack.rocketUntil > 0.0f)
			{
				m_turretAttack.rocketAim = angles;
				m_fForwardSpeed = m_fSideSpeed = m_fUpSpeed = 0.0f;
			}
			m_iButtons |= IN_ATTACK;
			m_iSelectWeapon = 0;
			return;
		}
	}
	// TODO 65: Apply stationary rocket/mortar precision aim before CBot::runPlayerMove() builds
	// cmd so outgoing commands carry exact angles prior to alterOutgoingUserCmd() (0 view-overridden).
	if (m_turretAttack.rocketUntil > 0.0f && isAlive())
	{
		m_vViewAngles.x = EmpiresActionArbitration::NormalizePitchDeg(m_turretAttack.rocketAim.x);
		m_vViewAngles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(m_turretAttack.rocketAim.y);
		m_vViewAngles.z = 0.0f;
		m_fForwardSpeed = m_fSideSpeed = m_fUpSpeed = 0.0f;
		return;
	}
	if (isEmpiresMortarActionActive() && m_mortar.aimRequested && m_mortar.aimComputed && isAlive())
	{
		m_vViewAngles.x = EmpiresActionArbitration::NormalizePitchDeg(m_mortar.aimAngles.x);
		m_vViewAngles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(m_mortar.aimAngles.y);
		m_vViewAngles.z = 0.0f;
		m_fForwardSpeed = m_fSideSpeed = m_fUpSpeed = 0.0f;
		return;
	}
}
