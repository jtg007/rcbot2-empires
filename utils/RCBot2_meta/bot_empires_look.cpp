// Infantry realistic look and combat polish (4 independently gated stages):
//   Stage 1 (rcbot_empires_smooth_look): decoupled critically-damped pitch/yaw
//     spring-damper + content-based look priorities (fixes shared m_fAimMoment
//     cross-axis wobble and phase-only look locking).
//   Stage 2 (rcbot_empires_nav_lookahead): level navmesh lookahead on slopes +
//     corner-bent chest-height LOS hold + bounded last-enemy extrapolation.
//   Stage 3 (rcbot_empires_smart_idle_look): anti-wall horizontal ray scan when
//     standing/holding + eye-level noise look + subtle per-bot idle drift.
//   Stage 4 (rcbot_empires_combat_polish): proactive tactical reload between
//     fights + asymmetric fire-alignment gate + long-range automatic bursts.
#include "bot_empires.h"
#include "bot_empires_binary.h"
#include "bot_empires_fire_line.h"
#include "bot_empires_look_logic.h"
#include "bot_buttons.h"
#include "in_buttons.h"
#include "bot_cvars.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#include "bot_navmesh_provider.h"
#include "bot_profile.h"
#include "bot_weapons.h"
#include "iplayerinfo.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player); // bot_empires_vehicle.cpp

extern IVEngineServer* engine;
extern IEngineTrace* enginetrace;
extern CGlobalVars* gpGlobals;
extern IPlayerInfoManager* playerinfomanager;
extern IServerGameEnts* servergameents;

namespace
{

EmpiresLookLogic::LookPriority PriorityForTask(const eLookTask task)
{
	switch (task)
	{
	case LOOK_ENEMY:
		return EmpiresLookLogic::LookPriority::CRITICAL;
	case LOOK_HURT_ORIGIN:
		return EmpiresLookLogic::LookPriority::URGENT;
	case LOOK_VECTOR:
	case LOOK_EDICT:
	case LOOK_BUILD:
	case LOOK_SNIPE:
		return EmpiresLookLogic::LookPriority::IMPORTANT;
	case LOOK_LAST_ENEMY:
	case LOOK_NOISE:
	case LOOK_WAYPOINT_AIM:
		return EmpiresLookLogic::LookPriority::INTERESTING;
	case LOOK_NONE:
	case LOOK_AROUND:
	case LOOK_WAYPOINT:
	case LOOK_WAYPOINT_NEXT_ONLY:
	case LOOK_GROUND:
	default:
		return EmpiresLookLogic::LookPriority::BORING;
	}
}

// ReGameDLL BendLineOfSight (cs_bot_vision.cpp): when the last-seen enemy spot
// is occluded behind a wall, sweep horizontal rays in 15-deg steps (+/-15..120)
// to find the nearest corner point with LOS to the target so the bot holds the
// doorway/corner instead of staring into the wall.
bool BendLineOfSightToCorner(edict_t* selfEdict, const Vector& eye, const Vector& target, Vector& outPoint)
{
	if (enginetrace == nullptr || selfEdict == nullptr)
		return false;

	CTraceFilterWorldAndPropsOnly filter;
	trace_t tr;
	Ray_t ray;
	ray.Init(eye, target);
	enginetrace->TraceRay(ray, MASK_SOLID_BRUSHONLY, &filter, &tr);
	if (!tr.startsolid && tr.fraction >= 0.98f)
	{
		outPoint = target;
		return true;
	}

	Vector to = target - eye;
	to.z = 0.0f;
	const float dist2D = to.Length2D();
	if (dist2D < 32.0f || dist2D > 2000.0f)
		return false;
	const float baseYaw = std::atan2(to.y, to.x);
	const float probeLen = (std::min)(dist2D, 450.0f);

	for (float offsetDeg = 15.0f; offsetDeg <= 120.0f; offsetDeg += 15.0f)
	{
		for (int side = 0; side < 2; ++side)
		{
			const float yaw = baseYaw + (side == 0 ? offsetDeg : -offsetDeg) * EmpiresLookLogic::kDegToRad;
			const Vector dir(std::cos(yaw), std::sin(yaw), 0.0f);
			const Vector end = eye + dir * probeLen;

			ray.Init(eye, end);
			enginetrace->TraceRay(ray, MASK_SOLID_BRUSHONLY, &filter, &tr);
			if (tr.startsolid)
				continue;
			const float visLen = probeLen * tr.fraction;
			for (float step = 64.0f; step <= visLen - 16.0f; step += 64.0f)
			{
				const Vector corner = eye + dir * step;
				ray.Init(corner, target);
				trace_t check;
				enginetrace->TraceRay(ray, MASK_SOLID_BRUSHONLY, &filter, &check);
				if (!check.startsolid && check.fraction >= 0.98f)
				{
					outPoint = corner;
					return true;
				}
			}
		}
	}
	return false;
}

} // namespace

void CBotEmpires::resetEmpiresLookState()
{
	m_look.pitchSpring.Reset();
	m_look.yawSpring.Reset();
	m_look.headSteady.Reset();
	m_look.springLastTime = 0.0f;
	m_look.contentPriority = EmpiresLookLogic::LookPriority::BORING;
	m_look.contentExpireAt = 0.0f;
	m_look.verticalHoldUntil = 0.0f;
	m_look.navLogAt = 0.0f;
	m_look.walkFace = EmpiresLookLogic::WalkFaceState();
	m_look.smartIdleLogAt = 0.0f;
	m_look.smartIdleWallPicks = 0;
	m_look.smartIdleOpenPicks = 0;
	m_look.combatOffTargetSince = -1.0f;
	m_look.combatBurstStart = -1.0f;
	m_look.combatPolishLogAt = 0.0f;
	m_look.tacticalReloadNextCheck = 0.0f;
	m_look.tacticalReloadGuard.Reset();
	for (int& maxClip : m_look.maxClipSeen)
		maxClip = 0;
	m_look.cornerCache = EmpiresCombatAim::CornerCache();
	m_look.aimErrTarget = -1;
	m_look.aimErrSince = 0.0f;
	m_look.aimErrNext = 0.0f;
	m_look.aimBaseErr = Vector(0.0f, 0.0f, 0.0f);
}

// Diagnostic (tester 04.12.: "bots walking at the enemy tanks backwards"): real foot velocity against
// the view. Every 30 s the walked and backward seconds per look task, plus each backward episode >= 1 s.
void CBotEmpires::trackEmpiresWalkView(const CBotCmd& command)
{
	struct WalkView
	{
		float last = 0.0f, logAt = 0.0f, moving = 0.0f, back[LOOK_MAX] = {};
		float episodeSecs = 0.0f, episodeDist = 0.0f;
		int episodeLook = 0;
	};
	static WalkView s_walk[RCBOT_MAXPLAYERS];
	if (gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr || m_pEdict->IsFree())
		return;
	const int idx = engine->IndexOfEdict(m_pEdict);
	if (idx <= 0 || idx >= RCBOT_MAXPLAYERS)
		return;
	WalkView& w = s_walk[idx];
	const float now = gpGlobals->curtime;
	const float dt = now - w.last;
	w.last = now;
	if (dt <= 0.0f || dt > 0.5f) // map change, respawn gap
	{
		if (dt < 0.0f)
			w = WalkView();
		w.last = now;
		return;
	}
	const bool onFoot = empiresInfantryLookContext() && !onLadder();
	Vector vel(0.0f, 0.0f, 0.0f);
	if (!CClassInterface::getVelocity(m_pEdict, &vel))
	{
		const CBaseEntity* base = m_pEdict->GetUnknown() != nullptr ? m_pEdict->GetUnknown()->GetBaseEntity() : nullptr;
		if (base != nullptr && EmpiresBinaryOffsetsTrusted())
			vel = *reinterpret_cast<const Vector*>(reinterpret_cast<const char*>(base) + 0x22c);
	}
	const float speed = vel.Length2D();
	const bool walking = onFoot && speed > 60.0f && speed < 600.0f;
	Vector fwd;
	AngleVectors(QAngle(0.0f, command.viewangles.y, 0.0f), &fwd);
	const bool backward = walking && (vel.x * fwd.x + vel.y * fwd.y) / speed < -0.5f;
	const int look = m_iLookTask >= 0 && m_iLookTask < LOOK_MAX ? static_cast<int>(m_iLookTask) : 0;
	if (walking)
		w.moving += dt;
	if (backward)
	{
		w.back[look] += dt;
		w.episodeSecs += dt;
		w.episodeDist += speed * dt;
		w.episodeLook = look;
	}
	else if (w.episodeSecs > 0.0f)
	{
		if (w.episodeSecs >= 1.0f)
		{
			edict_t* enemy = m_pEnemy.get();
			const bool seen = enemy != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY);
			RCBOT_DIAG("[RCBOT2] walk-backward userid=%d secs=%.1f dist=%.0f look=%s seen=%d enemy_dist=%.0f enemy_vehicle=%d "
				"skirmish=%d shaken=%d cover=%d order=%d lastseen=%.1f at=(%.0f %.0f %.0f)\n",
				engine->GetPlayerUserId(m_pEdict), w.episodeSecs, w.episodeDist, g_szLookTaskToString[w.episodeLook], seen ? 1 : 0,
				enemy != nullptr ? distanceFrom(enemy) : -1.0f,
				enemy != nullptr && EmpiresVehiclePlayerVehicle(this, enemy) >= 0 ? 1 : 0, m_skirmish.active ? 1 : 0,
				m_shaken.active ? 1 : 0, now < m_hurtCover.meshCoverUntil ? 1 : 0, isEmpiresCommanderMoveActive() ? 1 : 0,
				m_fLastSeeEnemy > 0.0f ? engine->Time() - m_fLastSeeEnemy : -1.0f,
				getOrigin().x, getOrigin().y, getOrigin().z);
		}
		w.episodeSecs = w.episodeDist = 0.0f;
	}
	if (now >= w.logAt)
	{
		if (w.logAt > 0.0f && w.moving > 1.0f)
		{
			float back = 0.0f;
			for (const float b : w.back)
				back += b;
			RCBOT_DIAG("[RCBOT2] walk-view userid=%d moving=%.1f backward=%.1f enemy=%.1f last_enemy=%.1f hurt=%.1f waypoint=%.1f vector=%.1f around=%.1f noise=%.1f\n",
				engine->GetPlayerUserId(m_pEdict), w.moving, back, w.back[LOOK_ENEMY], w.back[LOOK_LAST_ENEMY], w.back[LOOK_HURT_ORIGIN],
				w.back[LOOK_WAYPOINT] + w.back[LOOK_WAYPOINT_NEXT_ONLY], w.back[LOOK_VECTOR], w.back[LOOK_AROUND], w.back[LOOK_NOISE]);
		}
		w.logAt = now + 30.0f;
		w.moving = 0.0f;
		for (float& b : w.back)
			b = 0.0f;
	}
}

// Last word on the view of a walking bot: no look task may leave it walking backwards for no reason.
void CBotEmpires::faceEmpiresWalkDirection()
{
	if (!rcbot_empires_walk_face_route.GetBool() || engine == nullptr || m_pEdict == nullptr ||
		m_pEdict->GetUnknown() == nullptr)
		return;
	const CBaseEntity* base = m_pEdict->GetUnknown()->GetBaseEntity();
	if (base == nullptr)
		return;
	const float now = engine->Time();
	// Portable velocity via m_vecVelocity[0] SendProp; fallback to +0x22c or route direction.
	Vector vel(0.0f, 0.0f, 0.0f);
	if (!CClassInterface::getVelocity(m_pEdict, &vel))
	{
		if (EmpiresBinaryOffsetsTrusted())
			vel = *reinterpret_cast<const Vector*>(reinterpret_cast<const char*>(base) + 0x22c); // m_vecAbsVelocity
		else
		{
			vel = m_vMoveTo - getOrigin();
			vel.z = 0.0f;
			if (vel.NormalizeInPlace() > 24.0f)
				vel *= m_vVelocity.Length2D();
			else
				vel.Init();
		}
	}
	const Vector eye = getEyePosition();
	const Vector to = m_vLookAt - eye;

	EmpiresLookLogic::WalkFaceInput in;
	in.walking = empiresInfantryLookContext() && moveToIsValid() && !onLadder() && vel.Length2D() > 60.0f &&
		lookAtIsValid() && to.Length2D() > 1.0f && m_iLookTask != LOOK_GROUND;
	const bool seen = m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY);
	const bool ownRecent = m_pLastEnemy.get() != nullptr && !m_footCombat.lastEnemyReported && m_fLastSeeEnemy > 0.0f &&
		now - m_fLastSeeEnemy < EmpiresLookLogic::kLastEnemyHoldSec;
	const bool engaged = seen && m_footCombat.engaged;
	// TODO 61: Never rip a walking bot's gaze away from an enemy it is actively fighting or
	// clearly seeing within 1800 HU (previously WalkFace broke FOV after 1.5 s at > 900 HU).
	in.holdView = m_skirmish.active || m_shaken.active || engaged ||
		(seen && distanceFrom(m_pEnemy.get()) < 1800.0f);
	in.fightTarget = engaged || (ownRecent && !seen) || (m_iLookTask == LOOK_HURT_ORIGIN && now < m_fLookSetTime);
	in.actionTarget = seen || m_iLookTask == LOOK_VECTOR || m_iLookTask == LOOK_EDICT;
	const float moveYaw = std::atan2(vel.y, vel.x) * EmpiresLookLogic::kRadToDeg;
	in.lookOffMoveDeg = std::atan2(to.y, to.x) * EmpiresLookLogic::kRadToDeg - moveYaw;
	if (!EmpiresLookLogic::StepWalkFace(m_look.walkFace, in, now))
		return;
	Vector dir(vel.x, vel.y, 0.0f);
	dir.NormalizeInPlace();
	setLookAt(eye + dir * 400.0f);
}

bool CBotEmpires::empiresInfantryLookContext() const
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || m_pPlayerInfo == nullptr || m_pPlayerInfo->IsDead())
		return false;
	if (empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return false;
	return true;
}

bool CBotEmpires::handleCustomLookAtTask(const eLookTask lookTask, const float fTime)
{
	if (!rcbot_empires_smooth_look.GetBool() || !empiresInfantryLookContext() || engine == nullptr)
		return false;

	const float now = engine->Time();
	const EmpiresLookLogic::LookPriority newPri = PriorityForTask(lookTask);
	const bool sameTask = (m_iLookTask == lookTask);
	const bool accept = (lookTask == LOOK_HURT_ORIGIN && m_iLookTask != LOOK_ENEMY) ||
		EmpiresLookLogic::ShouldAcceptLookRequest(
		m_look.contentPriority,
		m_look.contentExpireAt,
		newPri,
		sameTask,
		now,
		m_look.headSteady.IsSteady(),
		m_look.headSteady.SteadyDuration(now));
	if (!accept)
		return true; // handled (rejected by content priority)

	m_iLookTask = lookTask;
	if (lookTask == LOOK_WAYPOINT || lookTask == LOOK_WAYPOINT_NEXT_ONLY ||
		lookTask == LOOK_BUILD || lookTask == LOOK_AROUND || lookTask == LOOK_GROUND || lookTask == LOOK_NONE)
	{
		resetEmpiresZoomIfNeeded("look-task", false);
	}
	m_iLookPriority = m_iMoveLookPriority;
	m_look.contentPriority = newPri;
	if (fTime > 0.0f)
	{
		m_fLookSetTime = now + fTime;
		m_look.contentExpireAt = now + fTime;
	}
	else if (!sameTask)
	{
		// Keep a short hold window for urgent/important tasks unless explicitly timed.
		const float hold = newPri >= EmpiresLookLogic::LookPriority::IMPORTANT ? 0.15f : 0.0f;
		m_fLookSetTime = now + hold;
		m_look.contentExpireAt = now + hold;
	}
	return true;
}

bool CBotEmpires::applyCustomLookAngles(const QAngle& requiredAngles, QAngle& viewAngles)
{
	// Etappe 4 / TODO 65: Apply guided RPG, mortar & turret-rocket precision aim at the look layer so
	// outgoing commands already carry the exact angles before alterOutgoingUserCmd() (0 view-overridden).
	if (m_rpg.guideUntil > 0.0f && gpGlobals != nullptr && gpGlobals->curtime < m_rpg.guideUntil)
	{
		edict_t* guideTarget = m_rpg.guideTarget.get();
		if (guideTarget != nullptr && CBotGlobals::entityIsValid(guideTarget) && engine != nullptr)
		{
			const int targetIdx = engine->IndexOfEdict(guideTarget);
			const bool targetIsPlayer = targetIdx > 0 && targetIdx <= gpGlobals->maxClients;
			const Vector aim = targetIsPlayer
				? (CBotGlobals::entityOrigin(guideTarget) + Vector(0.0f, 0.0f, 40.0f))
				: CBotGlobals::worldCenter(guideTarget);
			QAngle guideAngles;
			VectorAngles(aim - getEyePosition(), guideAngles);
			viewAngles.x = EmpiresActionArbitration::NormalizePitchDeg(guideAngles.x);
			viewAngles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(guideAngles.y);
			viewAngles.z = 0.0f;
			return true;
		}
	}
	if (m_turretAttack.rocketUntil > 0.0f)
	{
		viewAngles.x = EmpiresActionArbitration::NormalizePitchDeg(m_turretAttack.rocketAim.x);
		viewAngles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(m_turretAttack.rocketAim.y);
		viewAngles.z = 0.0f;
		return true;
	}
	if (isEmpiresMortarActionActive() && m_mortar.aimRequested && m_mortar.aimComputed)
	{
		viewAngles.x = EmpiresActionArbitration::NormalizePitchDeg(m_mortar.aimAngles.x);
		viewAngles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(m_mortar.aimAngles.y);
		viewAngles.z = 0.0f;
		return true;
	}
	if (m_vehicle.stage == EmpiresVehicleStage::REPAIR_ASSIST && m_vehicle.assistOverride)
	{
		viewAngles.x = EmpiresActionArbitration::NormalizePitchDeg(m_vehicle.view.x);
		viewAngles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(m_vehicle.view.y);
		viewAngles.z = 0.0f;
		return true;
	}
	if (!rcbot_empires_smooth_look.GetBool() || !empiresInfantryLookContext() || engine == nullptr)
		return false;

	const float now = engine->Time();
	float dt = gpGlobals != nullptr && gpGlobals->frametime > 0.0005f ? gpGlobals->frametime : 0.015f;
	if (m_look.springLastTime > 0.0f && now > m_look.springLastTime)
		dt = (std::min)(now - m_look.springLastTime, 0.1f);
	m_look.springLastTime = now;

	const bool combat = (m_iLookTask == LOOK_ENEMY) ||
		(m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY));
	const bool urgent = (m_iLookTask == LOOK_HURT_ORIGIN) || onLadder() || m_bIncreaseSensitivity;
	const float skill01 = m_pProfile != nullptr ? m_pProfile->m_fAimSkill : 0.8f;

	float targetPitch = requiredAngles.x;
	float targetYaw = requiredAngles.y;

	// "The bot stares at the sky as if something was there" (user 27.12., emp_vehicletraining_2013).
	if (requiredAngles.x < -20.0f && !onLadder() && now >= m_look.skyLogAt)
	{
		m_look.skyLogAt = now + 3.0f;
		const Vector at = getOrigin();
		RCBOT_DIAG("[RCBOT2] look-sky userid=%d pitch=%.0f view=%.0f task=%s look=(%.0f %.0f %.0f) at=(%.0f %.0f %.0f) enemy=%d seen=%d last_enemy=(%.0f %.0f %.0f) last_ago=%.1f reported=%d move=%d route=%d\n",
			engine->GetPlayerUserId(m_pEdict), requiredAngles.x, viewAngles.x,
			m_iLookTask >= 0 && m_iLookTask < LOOK_MAX ? g_szLookTaskToString[m_iLookTask] : "?",
			m_vLookAt.x, m_vLookAt.y, m_vLookAt.z, at.x, at.y, at.z,
			m_pEnemy.get() != nullptr ? engine->IndexOfEdict(m_pEnemy.get()) : -1, combat ? 1 : 0,
			m_vLastSeeEnemy.x, m_vLastSeeEnemy.y, m_vLastSeeEnemy.z,
			m_fLastSeeEnemy > 0.0f ? now - m_fLastSeeEnemy : -1.0f, m_footCombat.lastEnemyReported ? 1 : 0,
			moveToIsValid() ? 1 : 0, RCBotNavMeshProvider::IsActive(this) ? 1 : 0);
	}

	// Subtle per-bot idle drift when standing calmly (YaPB cv_aim_drift).
	if (rcbot_empires_smart_idle_look.GetBool() && !combat && !urgent &&
		m_iLookTask == LOOK_AROUND && !moveToIsValid())
	{
		const CBotWeapon* weapon = getCurrentWeapon();
		const bool sniper = weapon != nullptr && weapon->getWeaponInfo() != nullptr &&
			weapon->getWeaponInfo()->isScoped();
		float dYaw = 0.0f, dPitch = 0.0f;
		EmpiresLookLogic::ComputeIdleDrift(now, engine->IndexOfEdict(m_pEdict), sniper, dYaw, dPitch);
		targetYaw = EmpiresLookLogic::NormalizeAngle(targetYaw + dYaw);
		targetPitch = EmpiresLookLogic::ClampFloat(targetPitch + dPitch, -89.0f, 89.0f);
	}

	// Keep casual vertical looks level, while precision close-range actions (kit repair/build,
	// deployable/crate placement, turret upgrade, mortar/RPG, objective attack, vehicle repair assist)
	// receive unrestricted pitch via the central EffectiveCapabilities profile.
	const EmpiresActionArbitration::EvaluationResult actionEval = evaluateEmpiresActionOwner();
	const bool freezePitch = !combat && !urgent && !onLadder() &&
		!actionEval.capabilities.requiresPrecisionPitch &&
		m_iLookTask != LOOK_GROUND && (m_vLookAt - getEyePosition()).Length2D() < 48.0f;

	float pitch = viewAngles.x;
	float yaw = viewAngles.y;
	EmpiresLookLogic::StepViewAngles(m_look.pitchSpring, m_look.yawSpring,
		pitch, yaw, targetPitch, targetYaw, dt, combat, urgent, skill01, freezePitch);

	viewAngles.x = pitch;
	viewAngles.y = yaw;
	m_look.headSteady.Update(now, dt, pitch, yaw);
	return true;
}

bool CBotEmpires::resolveEmpiresRealisticLookVector()
{
	if (!empiresInfantryLookContext() || engine == nullptr)
		return false;

	const float now = engine->Time();
	const Vector eye = getEyePosition();
	const Vector origin = getOrigin();

	// Stage 3: Lift LOOK_NOISE to chest height instead of feet.
	if (m_iLookTask == LOOK_NOISE && rcbot_empires_smart_idle_look.GetBool())
	{
		if (m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY))
		{
			setLookAtTask(LOOK_ENEMY);
			return false;
		}
		if (!m_bListenPositionValid || m_fListenTime < now)
		{
			setLookAtTask(LOOK_WAYPOINT);
			return false;
		}
		setLookAt(m_vListenPosition + Vector(0.0f, 0.0f, EmpiresLookLogic::kLastEnemyChestLift));
		return true;
	}

	// Without a waypoint route the generic LOOK_WAYPOINT falls back to the navigator's previous point, which
	// only the old waypoints ever set: on navmesh maps that is the map origin (0 0 0). On
	// emp_vehicletraining_2013 (ground at z -6300) it lies in the sky. Such a bot looks around instead.
	const bool noWaypointRoute = m_pNavigator == nullptr || !m_pNavigator->hasNextPoint();

	// Stage 2: Level navmesh lookahead + corner-bent chest-height LOS hold.
	if (rcbot_empires_nav_lookahead.GetBool())
	{
		const bool navMoving = RCBotNavMeshProvider::IsActive(this) && moveToIsValid();
		// A stale LOOK_LAST_ENEMY or LOOK_WAYPOINT (or LOOK_AROUND while actively walking a navmesh route).
		if (m_iLookTask == LOOK_LAST_ENEMY)
		{
			if (m_pLastEnemy.get() != nullptr)
			{
				Vector target = m_vLastSeeEnemy + Vector(0.0f, 0.0f, EmpiresLookLogic::kLastEnemyChestLift);
				Vector corner;
				if (bendEmpiresLosToCorner(eye, target, corner))
					target = corner;
				setLookAt(target);
				return true;
			}
		}
		else if (m_iLookTask == LOOK_WAYPOINT || m_iLookTask == LOOK_WAYPOINT_NEXT_ONLY ||
			(m_iLookTask == LOOK_AROUND && navMoving))
		{
			// Own recent LOS loss: hold the last seen spot (or corner toward it) at chest height for 2.5 s.
			const bool selfSighted = m_pLastEnemy.get() != nullptr && !m_footCombat.lastEnemyReported;
			const float lastDist2D = selfSighted ? (m_vLastSeeEnemy - origin).Length2D() : 0.0f;
			if (EmpiresLookLogic::ShouldHoldLastEnemyLook(selfSighted, now, m_fLastSeeEnemy,
				EmpiresLookLogic::kLastEnemyHoldSec, lastDist2D))
			{
				Vector target = m_vLastSeeEnemy + Vector(0.0f, 0.0f, EmpiresLookLogic::kLastEnemyChestLift);
				Vector corner;
				if (bendEmpiresLosToCorner(eye, target, corner))
					target = corner;
				setLookAt(target);
				return true;
			}

			// Active navmesh route: smooth polyline lookahead kept level on flat/gentle slopes.
			Vector lookTarget;
			bool vertical = onLadder();
			if (vertical || m_vVelocity.z > 48.0f)
				m_look.verticalHoldUntil = now + 0.2f;
			const bool verticalHeld = vertical || now < m_look.verticalHoldUntil;

			if (RCBotNavMeshProvider::GetLookaheadTarget(this, EmpiresLookLogic::kDefaultNavLookaheadDist,
				lookTarget, vertical))
			{
				if (!vertical && !verticalHeld)
				{
					// Already level-clamped by PickNavLookaheadPoint.
				}
				setLookAt(lookTarget);
				if (gpGlobals != nullptr && gpGlobals->curtime >= m_look.navLogAt)
				{
					m_look.navLogAt = gpGlobals->curtime + 10.0f;
					QAngle want;
					VectorAngles(lookTarget - eye, want);
					CBotGlobals::fixFloatAngle(&want.x);
					RCBOT_DIAG("[RCBOT2] nav-look userid=%d pitch=%.1f yaw=%.1f vert=%d\n",
						engine->GetPlayerUserId(m_pEdict), want.x, want.y, vertical ? 1 : 0);
				}
				return true;
			}

			// Fallback when moving without waypoints or navmesh provider (e.g. direct setMoveTo):
			// look toward m_vMoveTo at eye level instead of staring into the ground.
			if (moveToIsValid() && (m_vMoveTo - origin).Length2D() > 32.0f &&
				(m_pNavigator == nullptr || !m_pNavigator->hasNextPoint()))
			{
				Vector target = m_vMoveTo;
				if (!verticalHeld)
					target.z = eye.z;
				else
					target.z += EmpiresLookLogic::kLastEnemyChestLift;
				setLookAt(target);
				return true;
			}
		}
	}

	// Stage 3: Smart anti-wall idle look when standing/holding.
	const bool idleWaypointLook = m_iLookTask == LOOK_WAYPOINT && noWaypointRoute;
	if ((m_iLookTask == LOOK_AROUND || idleWaypointLook) && rcbot_empires_smart_idle_look.GetBool() && enginetrace != nullptr)
	{
		// Check whether we are currently staring straight into a close wall.
		CTraceFilterWorldAndPropsOnly filter;
		Vector curFwd;
		AngleVectors(QAngle(0.0f, m_vViewAngles.y, 0.0f), &curFwd);
		Ray_t curRay;
		trace_t curTr;
		curRay.Init(eye, eye + curFwd * EmpiresLookLogic::kIdleMaxRayDist);
		enginetrace->TraceRay(curRay, MASK_SOLID_BRUSHONLY, &filter, &curTr);
		const float currentClear = curTr.startsolid ? 0.0f : curTr.fraction * EmpiresLookLogic::kIdleMaxRayDist;
		const bool facingWallNow = currentClear < EmpiresLookLogic::kIdleMinWallClearance;

		// The remembered point is a world position: after a respawn or a fall it lies far above or below us
		// (emp_crossroads 20261227-213839: 700 HU up, the bot looked at the sky).
		const bool stalePoint = std::fabs(m_vLookAroundOffset.z - eye.z) > 200.0f;

		if (m_fLookAroundTime < now || facingWallNow || stalePoint)
		{
			// If we recently saw an enemy ourselves (< 20 s), check if we can hold them or their corner.
			const bool hasRecentOwnThreat = m_pLastEnemy.get() != nullptr && !m_footCombat.lastEnemyReported &&
				(now - m_fLastSeeEnemy) < 20.0f && (m_vLastSeeEnemy - origin).Length2D() > 64.0f;
			float threatYaw = 0.0f;
			if (hasRecentOwnThreat)
			{
				const Vector toThreat = m_vLastSeeEnemy - origin;
				threatYaw = std::atan2(toThreat.y, toThreat.x) * EmpiresLookLogic::kRadToDeg;
			}

			constexpr int kNumRays = 8;
			EmpiresLookLogic::IdleRaySample samples[kNumRays];
			for (int i = 0; i < kNumRays; ++i)
			{
				const float yawDeg = EmpiresLookLogic::NormalizeAngle(m_vViewAngles.y + static_cast<float>(i) * 45.0f);
				Vector dir;
				AngleVectors(QAngle(0.0f, yawDeg, 0.0f), &dir);
				Ray_t ray;
				trace_t tr;
				ray.Init(eye, eye + dir * EmpiresLookLogic::kIdleMaxRayDist);
				enginetrace->TraceRay(ray, MASK_SOLID_BRUSHONLY, &filter, &tr);
				samples[i].yawDeg = yawDeg;
				samples[i].clearDist = tr.startsolid ? 0.0f : tr.fraction * EmpiresLookLogic::kIdleMaxRayDist;
				if (hasRecentOwnThreat)
				{
					const float diff = std::fabs(EmpiresLookLogic::AngleDiff(yawDeg, threatYaw));
					samples[i].threatBias = EmpiresLookLogic::ClampFloat(1.0f - diff / 90.0f, 0.0f, 1.0f);
				}
				else
				{
					samples[i].threatBias = 0.0f;
				}
			}

			float chosenYaw = m_vViewAngles.y;
			const float jitter = randomFloat(0.0f, 1.0f);
			EmpiresLookLogic::PickSmartIdleYaw(samples, kNumRays, m_vViewAngles.y, currentClear,
				EmpiresLookLogic::kIdleMinWallClearance, jitter, chosenYaw);

			Vector chosenFwd;
			AngleVectors(QAngle(0.0f, chosenYaw, 0.0f), &chosenFwd);
			m_vLookAroundOffset = eye + chosenFwd * 512.0f;
			m_fLookAroundTime = now + randomFloat(3.0f, 5.0f);

			if (facingWallNow)
				++m_look.smartIdleWallPicks;
			else
				++m_look.smartIdleOpenPicks;

			if (gpGlobals != nullptr && gpGlobals->curtime >= m_look.smartIdleLogAt)
			{
				m_look.smartIdleLogAt = gpGlobals->curtime + 30.0f;
				RCBOT_DIAG("[RCBOT2] smart-idle-look userid=%d wall_escapes=%d open_picks=%d cur_clear=%.0f chosen_yaw=%.0f\n",
					engine->GetPlayerUserId(m_pEdict), m_look.smartIdleWallPicks, m_look.smartIdleOpenPicks,
					currentClear, chosenYaw);
				m_look.smartIdleWallPicks = 0;
				m_look.smartIdleOpenPicks = 0;
			}
		}
		setLookAt(m_vLookAroundOffset);
		return true;
	}

	if (idleWaypointLook)
	{
		Vector ahead;
		AngleVectors(QAngle(0.0f, m_vViewAngles.y, 0.0f), &ahead);
		setLookAt(eye + ahead * 512.0f);
		return true;
	}
	return false;
}

void CBotEmpires::tickEmpiresTacticalReload()
{
	if (!rcbot_empires_combat_polish.GetBool() || !empiresInfantryLookContext() ||
		engine == nullptr || m_pWeapons == nullptr)
		return;

	CBotWeapon* weapon = getCurrentWeapon();
	if (weapon == nullptr || weapon->getWeaponInfo() == nullptr)
		return;

	// Read m_iClip1 from the live active weapon edict via SendProp instead of CBotWeapon's raw pointer:
	// across death/respawn or class switch the cached int* can read freed/reused memory (canyon 20261128-211331:
	// clip=5/33554432 on nf_scout_rifle, 14/1073741824 on nf_smg3; 213528: stale 17/30 reload loop).
	edict_t* activeEdict = CClassInterface::getCurrentWeapon(m_pEdict);
	if (activeEdict == nullptr || activeEdict->IsFree() || activeEdict->GetClassName() == nullptr ||
		std::strcmp(activeEdict->GetClassName(), weapon->getWeaponInfo()->getWeaponName()) != 0)
		return;
	int clip1 = -1;
	if (!readEmpiresEntityIntProperty(activeEdict, "m_iClip1", clip1) || clip1 < 0 || clip1 > 250)
		return;

	const int wid = weapon->getID();
	if (wid >= 0 && wid < kEmpiresMaxTrackedWeapons && clip1 > m_look.maxClipSeen[wid])
		m_look.maxClipSeen[wid] = clip1;

	const float now = engine->Time();
	if (now < m_look.tacticalReloadNextCheck)
		return;
	m_look.tacticalReloadNextCheck = now + 0.5f;

	const bool hasVisibleEnemy = m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY);
	const float sinceEnemy = m_fLastSeeEnemy > 0.0f ? (now - m_fLastSeeEnemy) : 100.0f;
	const bool busyAction = m_ammoCrate.stage != 0 || m_deploy.stage != 0 ||
		m_buildingAttack.mode != 0 || m_revive.target != 0 || m_heal.target != 0 ||
		m_heal.attacking || m_wreckClear.attacking || isEmpiresMortarActionActive() ||
		isEmpiresScoutBinocularActionActive() || isEmpiresEngineerBuildActionActive() ||
		isEmpiresEngineerRepairActionActive() || isEmpiresMineActionActive() ||
		m_commanderEntry.stage != 0 || m_commanderBuild.stage != 0 ||
		isEmpiresCommanderMoveActive();
	const bool meleeOrExplosive = weapon->isMelee() || weapon->isExplosive() || weapon->isSpecial();
	const int maxClip = (wid >= 0 && wid < kEmpiresMaxTrackedWeapons) ? m_look.maxClipSeen[wid] : 0;
	int primaryAmmoType = -1, secondaryAmmoType = -1;
	CClassInterface::getAmmoTypes(activeEdict, &primaryAmmoType, &secondaryAmmoType);
	const int reserve = primaryAmmoType >= 0 ? getAmmo(primaryAmmoType) : weapon->getAmmo(this);

	if (m_look.tacticalReloadGuard.IsBlocked(wid, clip1, now))
		return;

	if (EmpiresLookLogic::ShouldTacticalReload(hasVisibleEnemy, sinceEnemy, clip1, maxClip,
		reserve, busyAction, meleeOrExplosive))
	{
		if (m_look.tacticalReloadGuard.NoteAttempt(wid, clip1, now))
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=tactical-reload stage=1 reason=clip-unchanged userid=%d weapon=%s clip=%d/%d reserve=%d\n",
				engine->GetPlayerUserId(m_pEdict), weapon->getWeaponInfo()->getWeaponName(),
				clip1, maxClip, reserve);
			m_look.tacticalReloadNextCheck = now + 3.0f;
			return;
		}
		if (m_pButtons != nullptr && m_pButtons->canPressButton(IN_RELOAD))
			m_pButtons->holdButton(IN_RELOAD, 0.0f, 0.2f);
		else
			reload();
		m_look.tacticalReloadNextCheck = now + 3.0f;
		RCBOT_DIAG("[RCBOT2] tactical-reload userid=%d weapon=%s clip=%d/%d reserve=%d quiet=%.1f\n",
			engine->GetPlayerUserId(m_pEdict), weapon->getWeaponInfo()->getWeaponName(),
			clip1, maxClip, reserve, sinceEnemy);
	}
}

bool CBotEmpires::empiresCombatFireReady(edict_t* pEnemy, CBotWeapon* pWeapon)
{
	if (!rcbot_empires_combat_polish.GetBool() || pEnemy == nullptr || pWeapon == nullptr ||
		pWeapon->getWeaponInfo() == nullptr || engine == nullptr)
		return true;

	const float now = engine->Time();
	const Vector eye = getEyePosition();
	const int enemyIdx = engine->IndexOfEdict(pEnemy);
	Vector targetPos = CBotGlobals::entityOrigin(pEnemy) + Vector(0.0f, 0.0f, 36.0f);
	if (enemyIdx > 0 && enemyIdx <= gpGlobals->maxClients)
	{
		const bool enemyDucking = (CClassInterface::getPlayerFlags(pEnemy) & FL_DUCKING) != 0;
		targetPos = CBotGlobals::entityOrigin(pEnemy) + Vector(0.0f, 0.0f, enemyDucking ? 22.0f : 44.0f);
	}
	else if (ICollideable* col = pEnemy->GetCollideable())
	{
		targetPos = CBotGlobals::entityOrigin(pEnemy) + (col->OBBMins() + col->OBBMaxs()) * 0.5f;
	}
	Vector toEnemy = targetPos - eye;
	const float dist2D = toEnemy.Length2D();
	const float dist3D = toEnemy.Length();
	if (dist3D < 1.0f)
		return true;
	toEnemy /= dist3D;

	Vector myFwd;
	AngleVectors(CBotGlobals::playerAngles(m_pEdict), &myFwd); // CBot::eyeAngles() is inline in bot.cpp
	const float viewDot = DotProduct(myFwd, toEnemy);

	// Check whether the enemy is facing us (players only; buildings/vehicles count as facing us
	// so we never delay anti-turret/vehicle fire).
	float enemyDot = 1.0f;
	if (enemyIdx > 0 && enemyIdx <= gpGlobals->maxClients && playerinfomanager != nullptr)
	{
		IPlayerInfo* info = playerinfomanager->GetPlayerInfo(pEnemy);
		if (info != nullptr)
		{
			Vector enemyFwd;
			AngleVectors(info->GetAbsAngles(), &enemyFwd);
			Vector enemyToMe = getOrigin() - CBotGlobals::entityOrigin(pEnemy);
			enemyToMe.z = 0.0f;
			const float len = enemyToMe.Length2D();
			if (len > 1.0f)
			{
				enemyToMe /= len;
				enemyFwd.z = 0.0f;
				const float fl = enemyFwd.Length2D();
				if (fl > 0.01f)
					enemyDot = (enemyFwd.x * enemyToMe.x + enemyFwd.y * enemyToMe.y) / fl;
			}
		}
	}

	const bool melee = pWeapon->isMelee();
	const bool scoped = pWeapon->getWeaponInfo()->isScoped();
	const float offElapsed = m_look.combatOffTargetSince >= 0.0f ? (now - m_look.combatOffTargetSince) : 0.0f;

	if (!EmpiresLookLogic::ShouldAllowCombatFire(dist2D, viewDot, enemyDot, offElapsed, melee, scoped))
	{
		if (m_look.combatOffTargetSince < 0.0f)
			m_look.combatOffTargetSince = now;
		m_look.combatBurstStart = -1.0f;
		if (gpGlobals != nullptr && gpGlobals->curtime >= m_look.combatPolishLogAt)
		{
			m_look.combatPolishLogAt = gpGlobals->curtime + 5.0f;
			RCBOT_DIAG("[RCBOT2] fire-hold userid=%d reason=align dist=%.0f dot=%.3f enemy_dot=%.2f\n",
				engine->GetPlayerUserId(m_pEdict), dist2D, viewDot, enemyDot);
		}
		return false;
	}

	m_look.combatOffTargetSince = -1.0f;

	// TODO 61: 3-zone automatic burst cadence matched to Empires weapon bloom/decrement.
	const bool automatic = pWeapon->mustHoldAttack() && !melee && !pWeapon->isExplosive();
	const char* wName = pWeapon->getWeaponInfo()->getWeaponName();
	const bool highBloom = wName != nullptr &&
		(std::strcmp(wName, "weapon_emp_nf_rifle") == 0 ||
		 std::strcmp(wName, "weapon_emp_imp_rifle2") == 0 ||
		 std::strcmp(wName, "weapon_emp_nf_smg3") == 0);
	if (m_look.combatBurstStart < 0.0f)
		m_look.combatBurstStart = now;
	if (EmpiresLookLogic::ShouldPauseForCombatBurst(dist2D, automatic, scoped, highBloom,
		now - m_look.combatBurstStart))
		return false;

	return true;
}

namespace
{

class CFootFireLineFilter : public CTraceFilter
{
public:
	CFootFireLineFilter(const IHandleEntity* self, const Vector& selfOrigin, int selfTeam)
		: m_self(self), m_selfOrigin(selfOrigin), m_selfTeam(selfTeam)
	{
	}

	bool ShouldHitEntity(IHandleEntity* entity, int) override
	{
		if (entity == nullptr || entity == m_self)
			return false;
		if (servergameents != nullptr)
		{
			IServerUnknown* unk = static_cast<IServerUnknown*>(entity);
			CBaseEntity* base = unk != nullptr ? unk->GetBaseEntity() : nullptr;
			edict_t* ed = base != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
			const char* cls = ed != nullptr ? ed->GetClassName() : nullptr;
			if (cls != nullptr)
			{
				if (EmpiresFireLine::ShouldIgnoreEntityClassForFireLine(cls))
					return false;
				// Friendly player pressed right beside our eye (< 44 HU) must not trigger
				// false start-solid blocks (same rule as CSkirmishTraceFilter).
				if (std::strcmp(cls, "player") == 0 && CClassInterface::getTeam(ed) == m_selfTeam &&
					(CBotGlobals::entityOrigin(ed) - m_selfOrigin).Length2D() < 44.0f)
				{
					return false;
				}
			}
		}
		return true;
	}

private:
	const IHandleEntity* m_self;
	Vector m_selfOrigin;
	int m_selfTeam;
};

} // namespace

bool CBotEmpires::empiresHasClearFireLine(edict_t* pEnemy, CBotWeapon* pWeapon, int* outVerdict)
{
	if (outVerdict != nullptr)
		*outVerdict = static_cast<int>(EmpiresFireLine::FireLineVerdict::CLEAR);
	if (pEnemy == nullptr || pEnemy->IsFree() || enginetrace == nullptr || engine == nullptr)
		return true;

	const bool isMelee = pWeapon != nullptr && pWeapon->isMelee();
	const bool isExplosive = pWeapon != nullptr && pWeapon->isExplosive();
	const bool isGrenade = pWeapon != nullptr && pWeapon->getWeaponInfo() != nullptr &&
		pWeapon->getWeaponInfo()->isGrenade();
	const EmpiresFireLine::DeliveryMode mode =
		EmpiresFireLine::ClassifyWeaponDelivery(isMelee, isExplosive, isGrenade);
	const unsigned traceMask = EmpiresFireLine::TraceMaskForDelivery(mode);
	const float now = engine->Time();

	if (m_footCombat.fireLineTarget.get() == pEnemy &&
		m_footCombat.fireLineMask == traceMask &&
		m_footCombat.fireLineCheckedAt >= 0.0f &&
		(now - m_footCombat.fireLineCheckedAt) < EmpiresFireLine::kFireLineCacheTtlSec)
	{
		if (outVerdict != nullptr)
			*outVerdict = m_footCombat.fireLineVerdict;
		return m_footCombat.fireLineVerdict == static_cast<int>(EmpiresFireLine::FireLineVerdict::CLEAR);
	}

	const Vector eye = getEyePosition();
	const Vector targetOrigin = CBotGlobals::entityOrigin(pEnemy);
	CBaseEntity* targetBase = pEnemy->GetUnknown() != nullptr ? pEnemy->GetUnknown()->GetBaseEntity() : nullptr;
	CBaseEntity* targetVehicleBase = nullptr;
	const int enemyIdx = engine->IndexOfEdict(pEnemy);
	const bool isPlayerTarget = enemyIdx > 0 && gpGlobals != nullptr && enemyIdx <= gpGlobals->maxClients;
	if (isPlayerTarget)
	{
		const int vehIdx = EmpiresVehiclePlayerVehicle(this, pEnemy);
		if (vehIdx > 0)
		{
			edict_t* veh = engine->PEntityOfEntIndex(vehIdx);
			if (veh != nullptr && !veh->IsFree() && veh->GetUnknown() != nullptr)
				targetVehicleBase = veh->GetUnknown()->GetBaseEntity();
		}
	}

	CFootFireLineFilter filter(m_pEdict != nullptr ? m_pEdict->GetIServerEntity() : nullptr,
		getOrigin(), getTeam());
	EmpiresFireLine::LineTraceSample samples[3];
	int sampleCount = 0;

	if (isPlayerTarget && targetVehicleBase == nullptr)
	{
		const bool targetDucking = (CClassInterface::getFlags(pEnemy) & FL_DUCKING) != 0;
		float zOffsets[3];
		EmpiresFireLine::PlayerProbeOffsets(targetDucking, zOffsets);
		for (int i = 0; i < 3; ++i)
		{
			const Vector aimPt = targetOrigin + Vector(0.0f, 0.0f, zOffsets[i]);
			Ray_t ray;
			trace_t tr;
			ray.Init(eye, aimPt);
			enginetrace->TraceRay(ray, static_cast<int>(traceMask), &filter, &tr);
			samples[i].startSolid = tr.startsolid;
			samples[i].allSolid = tr.allsolid;
			samples[i].fraction = tr.fraction;
			samples[i].hitContents = static_cast<unsigned>(tr.contents);
			samples[i].hitTarget = tr.m_pEnt != nullptr && targetBase != nullptr && tr.m_pEnt == targetBase;
			++sampleCount;
			if (EmpiresFireLine::EvaluateSample(samples[i]) == EmpiresFireLine::FireLineVerdict::CLEAR)
				break;
		}
	}
	else
	{
		Vector aimPt = targetOrigin + Vector(0.0f, 0.0f, 36.0f);
		if (ICollideable* col = pEnemy->GetCollideable())
			aimPt = targetOrigin + (col->OBBMins() + col->OBBMaxs()) * 0.5f;
		Ray_t ray;
		trace_t tr;
		ray.Init(eye, aimPt);
		enginetrace->TraceRay(ray, static_cast<int>(traceMask), &filter, &tr);
		samples[0].startSolid = tr.startsolid;
		samples[0].allSolid = tr.allsolid;
		samples[0].fraction = tr.fraction;
		samples[0].hitContents = static_cast<unsigned>(tr.contents);
		samples[0].hitTarget = tr.m_pEnt != nullptr &&
			((targetBase != nullptr && tr.m_pEnt == targetBase) ||
			 (targetVehicleBase != nullptr && tr.m_pEnt == targetVehicleBase));
		sampleCount = 1;
	}

	const EmpiresFireLine::FireLineVerdict verdict = EmpiresFireLine::EvaluateMultiPoint(samples, sampleCount);
	m_footCombat.fireLineTarget = pEnemy;
	m_footCombat.fireLineCheckedAt = now;
	m_footCombat.fireLineMask = traceMask;
	m_footCombat.fireLineVerdict = static_cast<int>(verdict);
	if (outVerdict != nullptr)
		*outVerdict = m_footCombat.fireLineVerdict;
	return verdict == EmpiresFireLine::FireLineVerdict::CLEAR;
}

bool CBotEmpires::empiresGrenadeLineClear(const Vector& targetPos, edict_t* pTarget) const
{
	if (enginetrace == nullptr || m_pEdict == nullptr)
		return true;

	const Vector eye = getEyePosition();
	const Vector aimPt = targetPos + Vector(0.0f, 0.0f, 36.0f);
	CBaseEntity* targetBase = (pTarget != nullptr && !pTarget->IsFree() && pTarget->GetUnknown() != nullptr) ?
		pTarget->GetUnknown()->GetBaseEntity() : nullptr;

	CFootFireLineFilter filter(m_pEdict->GetIServerEntity(), getOrigin(),
		CClassInterface::getTeam(m_pEdict));
	Ray_t ray;
	trace_t tr;
	ray.Init(eye, aimPt);
	enginetrace->TraceRay(ray, static_cast<int>(EmpiresFireLine::kMaskEmpiresGrenade), &filter, &tr);

	EmpiresFireLine::LineTraceSample sample;
	sample.startSolid = tr.startsolid;
	sample.allSolid = tr.allsolid;
	sample.fraction = tr.fraction;
	sample.hitContents = static_cast<unsigned>(tr.contents);
	sample.hitTarget = tr.m_pEnt != nullptr && targetBase != nullptr && tr.m_pEnt == targetBase;
	return EmpiresFireLine::EvaluateSample(sample) == EmpiresFireLine::FireLineVerdict::CLEAR;
}

// combat_v2 1/3: BendLineOfSightToCorner costs up to ~129 traces a call and runs every frame while a
// lost corner is held. Reuse the answer for 0.2 s while bot and spot stay put (bot_empires_combat_aim.h).
bool CBotEmpires::bendEmpiresLosToCorner(const Vector& eye, const Vector& target, Vector& out)
{
	if (!EmpiresCombatAim::CornerCacheEnabled(rcbot_empires_combat_v2.GetInt()) || engine == nullptr)
		return BendLineOfSightToCorner(m_pEdict, eye, target, out);
	const float now = engine->Time();
	const EmpiresCombatAim::Vec3 e{ eye.x, eye.y, eye.z };
	const EmpiresCombatAim::Vec3 t{ target.x, target.y, target.z };
	bool found = false;
	EmpiresCombatAim::Vec3 r;
	if (!EmpiresCombatAim::CornerCacheLookup(m_look.cornerCache, now, e, t, found, r))
	{
		Vector corner = target;
		found = BendLineOfSightToCorner(m_pEdict, eye, target, corner);
		r = EmpiresCombatAim::Vec3{ corner.x, corner.y, corner.z };
		EmpiresCombatAim::CornerCacheStore(m_look.cornerCache, now, e, t, found, r);
	}
	if (found)
		out = Vector(r.x, r.y, r.z);
	if (gpGlobals != nullptr && gpGlobals->curtime >= m_look.cornerCacheLogAt)
	{
		m_look.cornerCacheLogAt = gpGlobals->curtime + 30.0f;
		RCBOT_DIAG("[RCBOT2] corner-cache userid=%d hits=%d misses=%d\n", engine->GetPlayerUserId(m_pEdict),
			m_look.cornerCache.hits, m_look.cornerCache.misses);
		m_look.cornerCache.hits = m_look.cornerCache.misses = 0;
	}
	return found;
}

// combat_v2 2/3: CBot::modAim with bell-shaped noise instead of a flat box, a small base error that
// settles in 0.8 s on a new target (no 0-error laser at standing targets; scoped snipers nearly exact)
// and a steady aim for the player-guided RPG. Movement error and the height aim stay as in CBot::modAim.
void CBotEmpires::modAim(edict_t* pEntity, Vector& v_origin, Vector* v_desired_offset, Vector& v_size,
	const float fDist, const float fDist2D)
{
	if (!EmpiresCombatAim::AimErrorEnabled(rcbot_empires_combat_v2.GetInt()) || rcbot_supermode.GetBool() ||
		pEntity == nullptr || v_desired_offset == nullptr || engine == nullptr || gpGlobals == nullptr ||
		m_pProfile == nullptr || !empiresInfantryLookContext())
	{
		CBot::modAim(pEntity, v_origin, v_desired_offset, v_size, fDist, fDist2D);
		return;
	}

	const float now = engine->Time();
	const CBotWeapon* weapon = getCurrentWeapon();
	const bool melee = weapon != nullptr && weapon->isMelee();
	const bool guidedRocket = weapon != nullptr && (weapon->getID() == 13 || weapon->getID() == 27);
	const float skill = m_pProfile->m_fAimSkill;
	const float errorScale = EmpiresCombatAim::AimErrorScale(guidedRocket);

	float velFactor = 0.003125f;
	float distFactor = 0.0f;
	if (melee)
		velFactor = 0.0f;
	else
	{
		if (fDist < 160.0f)
			velFactor = 0.001f;
		distFactor = 1.0f - skill + fDist * 0.000125f * (m_fFov / 90.0f);
	}

	float headOffset = v_size.z - 1.0f;
	const int index = engine->IndexOfEdict(pEntity);
	if (index > 0 && index <= gpGlobals->maxClients && !(CClassInterface::getPlayerFlags(pEntity) & FL_DUCKING) &&
		hasSomeConditions(CONDITION_SEE_ENEMY_HEAD) && m_fFov < BOT_DEFAULT_FOV)
		headOffset += v_size.z - 1.0f;

	Vector rel(0.5f, 0.5f, 0.5f);
	Vector enemyVel, myVel;
	if (CClassInterface::getVelocity(pEntity, &enemyVel) && CClassInterface::getVelocity(m_pEdict, &myVel))
		rel = (enemyVel - myVel) * velFactor;

	const auto bell = []()
	{
		return EmpiresCombatAim::BellNoise(randomFloat(-1.0f, 1.0f), randomFloat(-1.0f, 1.0f), randomFloat(-1.0f, 1.0f));
	};

	// Base error: resampled every 0.3 s (slow drift), smaller the longer the bot holds this target.
	if (index != m_look.aimErrTarget)
	{
		m_look.aimErrTarget = index;
		m_look.aimErrSince = now;
		m_look.aimErrNext = 0.0f;
	}
	if (now >= m_look.aimErrNext || now < m_look.aimErrSince)
	{
		bool scopedSteady = false;
		if (weapon != nullptr && weapon->getWeaponInfo() != nullptr && weapon->getWeaponInfo()->isScoped() &&
			weapon->getWeaponEntity() != nullptr)
		{
			bool scoped = false;
			scopedSteady = readEmpiresEntityBoolProperty(weapon->getWeaponEntity(), "m_bInIronSights", scoped) && scoped;
		}
		const float degrees = EmpiresCombatAim::BaseErrorDegrees(skill,
			EmpiresCombatAim::SettleFactor(now - m_look.aimErrSince), scopedSteady);
		const float radius = EmpiresCombatAim::BaseErrorLinear(degrees, fDist) * EmpiresCombatAim::kBellScale;
		m_look.aimBaseErr = Vector(bell() * radius, bell() * radius, bell() * radius);
		m_look.aimErrNext = now + EmpiresCombatAim::kBaseErrorResampleSeconds;
	}
	const Vector baseErr = melee ? Vector(0.0f, 0.0f, 0.0f) : m_look.aimBaseErr * errorScale;

	v_desired_offset->x = EmpiresCombatAim::MovementError(bell(), rel.x, distFactor, v_size.x) * errorScale + baseErr.x;
	v_desired_offset->y = EmpiresCombatAim::MovementError(bell(), rel.y, distFactor, v_size.y) * errorScale + baseErr.y;
	v_desired_offset->z = EmpiresCombatAim::MovementError(bell(), rel.z, distFactor, v_size.z) * errorScale + baseErr.z;
	v_desired_offset->z += headOffset * skill + randomFloat(0.0f, 1.0f - skill) * headOffset * errorScale;

	if (guidedRocket)
		++m_look.aimSteadyRocket;
	if (gpGlobals->curtime >= m_look.aimLogAt)
	{
		m_look.aimLogAt = gpGlobals->curtime + 30.0f;
		RCBOT_DIAG("[RCBOT2] aim-v2 userid=%d target=%d dist=%.0f base=%.1f settle=%.2f steady_rpg=%d\n",
			engine->GetPlayerUserId(m_pEdict), index, fDist, m_look.aimBaseErr.Length(), now - m_look.aimErrSince,
			m_look.aimSteadyRocket);
		m_look.aimSteadyRocket = 0;
	}
}
