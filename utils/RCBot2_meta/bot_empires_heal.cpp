// Engineer heals hurt teammates with the kit.
//
// CWeaponNFEngineerKit::PrimaryAttack (server_srv.so 0x3cf110) traces 100 units from the eye; a
// same-team player hit there gets CEmpPlayer::SetHealth and the kit spends one round. The kit
// places the selected deployable instead while m_iEngineerBuildItem != 0, and ItemPostFrame skips
// PrimaryAttack with an empty clip. The bot walks up to a nearby hurt teammate, aims at the
// chest and holds attack until the teammate is full, moves away or nothing changes.
#include "bot_empires.h"
#include "bot_empires_binary.h"
#include "bot_empires_lawliet.h"
#include "bot_empires_native_placement.h"
#include "bot_globals.h"
#include "bot_cvars.h"
#include "bot_getprop.h"
#include "bot_navmesh_api.h"
#include "bot_schedule.h"
#include "in_buttons.h"
#include "bot_buttons.h"
#include "iplayerinfo.h"
#include <cmath>
#include <cstring>

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player); // bot_empires_vehicle.cpp

namespace
{
constexpr float kHealSearchRange = 700.0f;
constexpr float kHealReach = 88.0f;      // eye to chest centre; the kit traces 100 to the hull
constexpr float kHealCloseIn = 220.0f;   // from here walk straight at the chest like the repair action
constexpr float kHealNoHealWindow = 4.0f; // in reach, no HP gained
constexpr float kHealApproachWindow = 8.0f;

// Seated commanders in Empires detach m_hVehicle (-1), report IsInAVehicle()==false and move their
// player entity to (0, 0, 0) (coast 20261128-230321 / 20261129-001717). Never walk to them for healing.
bool PlayerInCommanderMode(edict_t* player)
{
	if (engine == nullptr || player == nullptr || player->IsFree())
		return false;
	bool commander = false;
	EmpiresNativePlacement::ContextIdentity identity;
	if (EmpiresNativePlacement::CaptureContext(engine->IndexOfEdict(player), identity) &&
		EmpiresNativePlacement::ReadCommanderMode(identity, commander) && commander)
		return true;
	const Vector o = CBotGlobals::entityOrigin(player);
	return o.x == 0.0f && o.y == 0.0f && o.z == 0.0f;
}
constexpr float kHealTimeout = 25.0f;
constexpr float kHealSkip = 30.0f;
constexpr int kReviveReserve = 50; // Command_emp_revive needs 50 clip

struct HealClaim
{
	int engineerUserId = -1;
	float until = 0.0f;
	float since = 0.0f; // first claim of this heal, caps how long a bot patient waits
};
HealClaim s_healClaim[MAX_PLAYERS + 1];

// TODO 5.26 / 8.6: human medic voice call (emp_menu_command 31/32 on foot), one active caller per team.
struct HumanMedicCall
{
	int callerUserId = -1;
	int callerIndex = -1;
	float until = 0.0f;
};
HumanMedicCall s_humanMedicCall[4];
constexpr float kHumanMedicCallRange = 2200.0f;

Vector Chest(edict_t* player)
{
	return CBotGlobals::entityOrigin(player) + Vector(0.0f, 0.0f, 40.0f);
}

const char* KitName(int team)
{
	return team == EMP_TEAM_NF ? "weapon_emp_nf_engineer_kit" : "weapon_emp_imp_engineer_kit";
}

edict_t* CarriedKit(edict_t* self, int team)
{
	const CBaseHandle* weapons = CClassInterface::getWeaponList(self);
	if (weapons == nullptr)
		return nullptr;
	for (int slot = 0; slot < MAX_WEAPONS; ++slot)
	{
		edict_t* weapon = EmpiresCarriedWeapon(weapons[slot]);
		if (weapon != nullptr && std::strcmp(weapon->GetClassName(), KitName(team)) == 0)
			return weapon;
	}
	return nullptr;
}
} // namespace

// stopMoving() is priority-aware: from getTasks/modThink it lost against the running move task
// (the patient kept walking, run 20261122-233430). Stop with the override priority, as the
// engineer resupply fixture does.
void CBotEmpires::holdEmpiresHealPosition()
{
	const int saved = m_iMoveLookPriority;
	setMoveLookPriority(MOVELOOK_OVERRIDE);
	stopMoving();
	setMoveLookPriority(saved);
	m_fForwardSpeed = 0.0f;
	m_fSideSpeed = 0.0f;
}

void CBotEmpires::lookEmpiresHealTarget(const Vector& at)
{
	const int saved = m_iMoveLookPriority;
	setMoveLookPriority(MOVELOOK_OVERRIDE);
	setLookVector(at);
	setLookAtTask(LOOK_VECTOR, 0.25f);
	setMoveLookPriority(saved);
}

bool EmpiresIsHuman(edict_t* player)
{
	if (player == nullptr || player->IsFree() || playerinfomanager == nullptr)
		return false;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(player);
	if (info == nullptr || !info->IsConnected() || info->IsHLTV())
		return false;
	const int testUid = rcbot_empires_test_human_userid.GetInt();
	return !info->IsFakeClient() || (testUid > 0 && engine != nullptr && engine->GetPlayerUserId(player) == testUid);
}

bool EmpiresIsHumanUserId(int userId)
{
	return userId > 0 && EmpiresIsHuman(CBotGlobals::playerByUserId(userId));
}

void EmpiresRecordHumanMedicCall(edict_t* player)
{
	if (!rcbot_empires_tactical_callouts.GetBool() || player == nullptr || player->IsFree() ||
		engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr)
		return;
	if (!EmpiresIsHuman(player))
		return;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(player);
	if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsInAVehicle())
		return;
	const int team = info->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	const int hp = info->GetHealth(), maxHp = info->GetMaxHealth();
	if (maxHp <= 0 || hp <= 0 || hp >= maxHp - 5)
		return;
	const int uid = engine->GetPlayerUserId(player);
	s_humanMedicCall[team] = { uid, engine->IndexOfEdict(player), gpGlobals->curtime + 35.0f };
	RCBOT_DIAG("[RCBOT2] heal medic-call-recorded team=%d human=%d hp=%d/%d\n", team, uid, hp, maxHp);
}

void CBotEmpires::endEmpiresHeal(const char* reason, const float skipFor)
{
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	edict_t* target = m_heal.target > 0 && engine != nullptr ? engine->PEntityOfEntIndex(m_heal.target) : nullptr;
	IPlayerInfo* info = target != nullptr && playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(target) : nullptr;
	RCBOT_DIAG("[RCBOT2] heal end userid=%d target_userid=%d reason=%s hp=%d->%d secs=%.1f\n",
		engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, m_heal.targetUserId, reason, m_heal.startHealth,
		info != nullptr ? info->GetHealth() : -1, now - m_heal.started);
	if (m_heal.target > 0 && m_heal.target <= MAX_PLAYERS &&
		s_healClaim[m_heal.target].engineerUserId == (engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1))
		s_healClaim[m_heal.target] = HealClaim();
	if (skipFor > 0.0f)
	{
		m_heal.skipUserId = m_heal.targetUserId;
		m_heal.skipUntil = now + skipFor;
	}
	if (m_heal.attacking && m_pButtons != nullptr)
		m_pButtons->letGo(IN_ATTACK);
	m_heal.attacking = false;
	m_heal.target = 0;
	m_heal.targetUserId = -1;
	m_heal.nextSearch = now + 1.0f;
	cancelNavigationAttempt("heal-end");
}

bool CBotEmpires::handleEmpiresHeal()
{
	if (gpGlobals == nullptr || engine == nullptr || playerinfomanager == nullptr || m_pPlayerInfo == nullptr ||
		m_pSchedules == nullptr)
		return false;
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	const int userId = engine->GetPlayerUserId(m_pEdict);
	const bool enemy = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr;
	const char* busy = m_pPlayerInfo->IsDead() || !isEmpiresEngineerClass() ? "not-engineer" :
		empiresVehicleOwnsBot() || m_pPlayerInfo->IsInAVehicle() ? "vehicle" :
		enemy ? "enemy" :
		m_revive.target != 0 ? "revive" :
		m_ammoCrate.stage != 0 ? "ammo-crate" :
		m_buildAssign.stage > 0 ? "build-assign" :
		m_deploy.stage >= 2 ? "deploy" :
		m_turretBuild.armed || m_turretBuild.building > 0 ? "turret" :
		isEmpiresEngineerRepairActionActive() || isEmpiresEngineerBuildActionActive() ||
			isEmpiresEngineerResupplyActionActive() ? "kit-action" :
		commanderDutyBlocksSideTasks() ? "commander" : nullptr;
	if (busy != nullptr)
	{
		if (m_heal.target > 0)
			endEmpiresHeal(busy, 0.0f);
		return false;
	}

	edict_t* kit = CarriedKit(m_pEdict, team);
	int clip = -1;
	if (kit == nullptr || !readEmpiresEntityIntProperty(kit, "m_iClip1", clip))
		clip = -1;
	const CBaseEntity* self = m_pEdict->GetUnknown() != nullptr ? m_pEdict->GetUnknown()->GetBaseEntity() : nullptr;
	// Keep a revive charge when this engineer has the Revive skill (+0x121f, see bot_empires_revive.cpp).
	const bool reviveSkill = self != nullptr && EmpiresBinaryOffsetsTrusted() &&
		reinterpret_cast<const char*>(self)[0x121f] != 0;
	const int reserve = reviveSkill ? kReviveReserve : 0;

	edict_t* target = m_heal.target > 0 ? engine->PEntityOfEntIndex(m_heal.target) : nullptr;
	if (m_heal.target == 0)
	{
		if (now < m_heal.nextSearch)
			return false;
		m_heal.nextSearch = now + 0.75f;
		if (clip <= reserve)
			return false;
		const Vector eye = getEyePosition();
		const EmpiresSquadDoctrine::EngineerDoctrineProfile engDoc = getEmpiresEngineerSupportDoctrine();
		int mySquad = 0;
		if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", mySquad) || mySquad < 0)
			mySquad = 0;
		const bool strictHumanOrder = hasActiveHumanCommanderOrder();
		float bestScore = 1.0e9f;
		for (int i = 1; i <= gpGlobals->maxClients && i <= MAX_PLAYERS; ++i)
		{
			edict_t* player = engine->PEntityOfEntIndex(i);
			if (player == nullptr || player->IsFree() || player == m_pEdict)
				continue;
			IPlayerInfo* info = playerinfomanager->GetPlayerInfo(player);
			if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsInAVehicle() ||
				info->GetTeamIndex() != team || info->GetHealth() <= 0)
				continue;
			const int health = info->GetHealth(), maxHealth = info->GetMaxHealth();
			const int targetUserId = engine->GetPlayerUserId(player);
			const bool medicCaller = rcbot_empires_tactical_callouts.GetBool() &&
				(team == EMP_TEAM_NF || team == EMP_TEAM_BE) &&
				s_humanMedicCall[team].callerUserId == targetUserId &&
				now < s_humanMedicCall[team].until && EmpiresIsHuman(player);
			if (strictHumanOrder && !medicCaller)
				continue;
			if (maxHealth <= 0 || (!medicCaller && (health >= maxHealth - 15 || health * 100 >= maxHealth * 85)) ||
				(medicCaller && health >= maxHealth - 5))
				continue;
			if (targetUserId == m_heal.skipUserId && now < m_heal.skipUntil)
				continue;
			if (CBot* targetBot = CBots::getBotPointer(player); targetBot != nullptr)
			{
				CBotEmpires* tb = static_cast<CBotEmpires*>(targetBot);
				if (tb->commanderDutyBlocksSideTasks() || EmpiresLawlietBlocksSideTasks(team, i) ||
					EmpiresActionArbitration::BlocksMedicSeekWait(tb->captureEmpiresActionOwnerSnapshot()))
					continue;
			}
			const HealClaim& claim = s_healClaim[i];
			if (claim.engineerUserId >= 0 && claim.engineerUserId != userId && claim.until > now)
				continue;
			const Vector chest = Chest(player);
			const float distance = (chest - eye).Length();
			int targetSquad = 0;
			const bool sameSquad = mySquad > 0 && readEmpiresEntityIntProperty(player, "m_iSquad", targetSquad) &&
				targetSquad == mySquad;
			const float baseHealRange = kHealSearchRange + (sameSquad ? engDoc.healRangeBonusHu : 0.0f);
			const float maxRange = medicCaller ? kHumanMedicCallRange : baseHealRange;
			if (distance > (medicCaller ? kHumanMedicCallRange : baseHealRange * 2.0f))
				continue;
			const char* reject = distance > maxRange ? "far" :
				(!medicCaller && std::fabs(chest.z - eye.z) > 150.0f) ? "height" :
				(!medicCaller && !CBotGlobals::isVisible(m_pEdict, eye, chest)) ? "not-visible" : nullptr;
			if (reject != nullptr)
			{
				if (now >= m_heal.nextLog)
				{
					m_heal.nextLog = now + 5.0f;
					RCBOT_DIAG("[RCBOT2] heal skip userid=%d target_userid=%d reason=%s hp=%d dist=%.0f\n", userId,
						targetUserId, reject, health, distance);
				}
				continue;
			}
			float score = distance - static_cast<float>(maxHealth - health) * 4.0f;
			// TODO 8.3 / 5.26: humans first, and an explicit human medic call outranks nearby idle heals.
			if (medicCaller)
				score -= 2000.0f;
			else if (rcbot_empires_humans_first.GetBool() && EmpiresIsHuman(player))
				score -= 1000.0f;
			else if (sameSquad)
				score += engDoc.healSquadScoreBonus;
			if (score < bestScore)
			{
				bestScore = score;
				target = player;
			}
		}
		if (target == nullptr)
			return false;
		IPlayerInfo* info = playerinfomanager->GetPlayerInfo(target);
		releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::HEAL_REVIVE, "heal");
		m_heal.target = engine->IndexOfEdict(target);
		m_heal.targetUserId = engine->GetPlayerUserId(target);
		m_heal.startHealth = m_heal.lastHealth = info->GetHealth();
		m_heal.started = m_heal.progressAt = now;
		m_heal.bestDistance = (Chest(target) - eye).Length();
		m_heal.nextNav = 0.0f;
		m_heal.attacking = false;
		m_heal.inReach = false;
		m_heal.navGoal = vec3_origin;
		RCBOT_DIAG("[RCBOT2] heal start userid=%d target_userid=%d hp=%d/%d dist=%.0f clip=%d\n", userId,
			m_heal.targetUserId, m_heal.startHealth, info->GetMaxHealth(), m_heal.bestDistance, clip);
	}

	IPlayerInfo* info = target != nullptr && !target->IsFree() ? playerinfomanager->GetPlayerInfo(target) : nullptr;
	if (info == nullptr || engine->GetPlayerUserId(target) != m_heal.targetUserId || !info->IsConnected() ||
		info->IsDead() || info->GetTeamIndex() != team)
	{
		endEmpiresHeal("target-gone", 0.0f);
		return false;
	}
	if (info->IsInAVehicle())
	{
		endEmpiresHeal("target-in-vehicle", 0.0f);
		return false;
	}
	const int health = info->GetHealth();
	if (health >= info->GetMaxHealth())
	{
		endEmpiresHeal("healed", 0.0f);
		return false;
	}
	if (clip <= reserve)
	{
		endEmpiresHeal(clip <= 0 ? "clip-empty" : "revive-reserve", kHealSkip);
		return false;
	}
	if (now - m_heal.started > kHealTimeout)
	{
		RCBOT_DIAG("[RCBOT2] stall-escalate who=healer stage=3 reason=timeout userid=%d target_userid=%d\n", userId,
			m_heal.targetUserId);
		endEmpiresHeal("timeout", kHealSkip);
		return false;
	}
	// TODO 8.3: healing a bot while a hurt human waits in reach -> the human first.
	if (rcbot_empires_humans_first.GetBool() && now >= m_heal.humanCheck && !EmpiresIsHuman(target))
	{
		m_heal.humanCheck = now + 1.0f;
		const Vector eyeNow = getEyePosition();
		for (int i = 1; i <= gpGlobals->maxClients && i <= MAX_PLAYERS; ++i)
		{
			edict_t* player = engine->PEntityOfEntIndex(i);
			if (player == nullptr || player == target || player == m_pEdict || !EmpiresIsHuman(player))
				continue;
			IPlayerInfo* hi = playerinfomanager->GetPlayerInfo(player);
			if (hi == nullptr || hi->IsDead() || hi->IsInAVehicle() || hi->GetTeamIndex() != team ||
				hi->GetMaxHealth() <= 0 || hi->GetHealth() <= 0 || hi->GetHealth() * 100 >= hi->GetMaxHealth() * 85)
				continue;
			const HealClaim& other = s_healClaim[i];
			if (other.engineerUserId >= 0 && other.engineerUserId != userId && other.until > now)
				continue;
			const Vector hc = Chest(player);
			if ((hc - eyeNow).Length() > kHealSearchRange || std::fabs(hc.z - eyeNow.z) > 150.0f ||
				!CBotGlobals::isVisible(m_pEdict, eyeNow, hc))
				continue;
			RCBOT_DIAG("[RCBOT2] heal human-first userid=%d bot_userid=%d human_userid=%d hp=%d\n", userId,
				m_heal.targetUserId, engine->GetPlayerUserId(player), hi->GetHealth());
			endEmpiresHeal("human-first", 0.0f);
			m_heal.nextSearch = 0.0f;
			return false;
		}
	}
	HealClaim& claim = s_healClaim[m_heal.target];
	if (claim.engineerUserId != userId)
		claim.since = now;
	claim.engineerUserId = userId;
	claim.until = now + 0.5f;

	const Vector eye = getEyePosition();
	const Vector chest = Chest(target);
	const float distance = (chest - eye).Length();
	if (health > m_heal.lastHealth && distance <= kHealReach)
		m_heal.progressAt = now;
	m_heal.lastHealth = health;
	if (now >= m_heal.nextLog)
	{
		m_heal.nextLog = now + 2.0f;
		RCBOT_DIAG("[RCBOT2] heal tick userid=%d target_userid=%d hp=%d dist=%.0f attacking=%d clip=%d\n", userId,
			m_heal.targetUserId, health, distance, m_heal.attacking ? 1 : 0, clip);
	}

	if (distance <= kHealReach && !m_heal.inReach)
		m_heal.progressAt = now; // the no-heal window starts in reach
	m_heal.inReach = distance <= kHealReach;
	if (distance > kHealReach)
	{
		if (m_heal.attacking)
			m_pButtons->letGo(IN_ATTACK);
		m_heal.attacking = false;
		if (distance < m_heal.bestDistance - 48.0f)
		{
			m_heal.bestDistance = distance;
			m_heal.progressAt = now;
		}
		else if (now - m_heal.progressAt > kHealApproachWindow)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=healer stage=2 reason=no-approach userid=%d target_userid=%d dist=%.0f\n",
				userId, m_heal.targetUserId, distance);
			endEmpiresHeal("no-approach", kHealSkip);
			return false;
		}
		if (distance > kHealSearchRange + 300.0f)
		{
			endEmpiresHeal("target-left", 10.0f);
			return false;
		}
		const bool visible = CBotGlobals::isVisible(m_pEdict, eye, chest);
		if (distance < kHealCloseIn && visible)
		{
			// setMoveTo stopped about 100 short of a standing teammate (run 20261122-232050);
			// face the chest and walk forward, as the building repair does.
			if (!m_pSchedules->isEmpty() || m_navigationIntent.active)
			{
				cancelNavigationAttempt("heal-close");
				m_pSchedules->freeMemory();
			}
			holdEmpiresHealPosition();
			lookEmpiresHealTarget(chest);
			Vector forward;
			AngleVectors(m_vViewAngles, &forward);
			Vector want = chest - eye;
			want.z = 0.0f;
			forward.z = 0.0f;
			if (want.NormalizeInPlace() > 1.0f && forward.NormalizeInPlace() > 0.1f && forward.Dot(want) > 0.9f)
				m_fForwardSpeed = 220.0f;
			return true;
		}
		// Route like the revive walk: replan when idle or when the teammate moved off the goal,
		// not every frame (cancelling every 1.5 s kept the engineer in place, run 20261122-232840).
		const Vector goal = CBotGlobals::entityOrigin(target);
		const bool idle = m_pSchedules->isEmpty();
		if (now >= m_heal.nextNav && (idle || (goal - m_heal.navGoal).Length2D() > 150.0f))
		{
			m_heal.nextNav = now + 1.5f;
			m_heal.navGoal = goal;
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "heal", 0.0f);
			cancelNavigationAttempt("heal");
			if (!m_pSchedules->isEmpty())
				m_pSchedules->freeMemory();
			if (!requestNavigation(goal, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			{
				endEmpiresHeal("no-route", kHealSkip);
				return false;
			}
		}
		return true;
	}

	// In reach: stand, kit out, no deployable selected, aim at the chest, hold attack once aimed.
	if (!m_pSchedules->isEmpty() || m_navigationIntent.active)
	{
		cancelNavigationAttempt("heal-reach");
		m_pSchedules->freeMemory();
	}
	holdEmpiresHealPosition();
	if (now - m_heal.progressAt > kHealNoHealWindow)
	{
		RCBOT_DIAG("[RCBOT2] stall-escalate who=healer stage=1 reason=no-heal userid=%d target_userid=%d hp=%d dist=%.0f\n",
			userId, m_heal.targetUserId, health, distance);
		endEmpiresHeal("no-heal", kHealSkip);
		return false;
	}
	lookEmpiresHealTarget(chest);
	const edict_t* weapon = CClassInterface::getCurrentWeapon(m_pEdict);
	const bool kitActive = weapon != nullptr && !weapon->IsFree() && weapon->GetClassName() != nullptr &&
		std::strcmp(weapon->GetClassName(), KitName(team)) == 0;
	if (!kitActive)
	{
		selectWeaponName(KitName(team));
		return true;
	}
	int item = 0;
	if (readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerBuildItem", item) && item != 0)
	{
		if (now >= m_heal.nextNav && helpers != nullptr)
		{
			m_heal.nextNav = now + 0.5f;
			helpers->ClientCommand(m_pEdict, "engSelect 0\n");
		}
		return true;
	}
	Vector forward;
	AngleVectors(m_vViewAngles, &forward);
	Vector want = chest - eye;
	want.NormalizeInPlace();
	if (forward.Dot(want) < 0.985f) // about 10 degrees
	{
		if (m_heal.attacking)
			m_pButtons->letGo(IN_ATTACK);
		m_heal.attacking = false;
		return true;
	}
	m_heal.attacking = true;
	primaryAttack(true, 0.3f);
	return true;
}

bool CBotEmpires::isEmpiresHealPatientWaiting() const
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		m_pPlayerInfo->IsDead() || m_pPlayerInfo->IsInAVehicle() ||
		m_pPlayerInfo->GetHealth() <= 0)
		return false;
	return m_heal.patientHeld || m_humanHealWait.active;
}

void CBotEmpires::abortEmpiresMedicSeekWait(const char* reason)
{
	const char* why = (reason != nullptr && reason[0] != '\0') ? reason : "preempted";
	if (m_humanHealWait.active)
	{
		const int prevHuman = m_humanHealWait.humanUserId;
		const int hp = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetHealth() : -1;
		const int maxHp = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetMaxHealth() : -1;
		m_humanHealWait.reset();
		RCBOT_DIAG("[RCBOT2] heal human-patient-end userid=%d human=%d reason=%s hp=%d/%d\n",
			engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
			prevHuman, why, hp, maxHp);
	}
	if (m_heal.patientHeld)
	{
		m_heal.patientHeld = false;
		RCBOT_DIAG("[RCBOT2] heal patient-release userid=%d\n",
			engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1);
	}
	if (m_seekMedic.userId >= 0)
		endEmpiresSeekMedic(why, 2.0f);
}

// A bot being healed waits for its engineer like a player would: no enemy in sight, the engineer
// within 450 units, for at most 8 s per heal (a teammate walking on at the same speed kept the
// engineer 220 behind, run 20261122-232536).
bool CBotEmpires::empiresHealPatientWaiting()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr || m_pPlayerInfo == nullptr ||
		m_pPlayerInfo->IsDead() || m_pPlayerInfo->IsInAVehicle())
		return false;
	const int index = engine->IndexOfEdict(m_pEdict);
	if (index <= 0 || index > MAX_PLAYERS)
		return false;
	const float now = gpGlobals->curtime;
	const bool busyOrCombat = commanderDutyBlocksSideTasks() ||
		EmpiresLawlietBlocksSideTasks(getTeam(), index) ||
		EmpiresActionArbitration::BlocksMedicSeekWait(captureEmpiresActionOwnerSnapshot());
	const HealClaim& claim = s_healClaim[index];
	if (claim.engineerUserId >= 0 && claim.until > now && now - claim.since <= 8.0f && !busyOrCombat)
	{
		edict_t* engineer = CBotGlobals::playerByUserId(claim.engineerUserId);
		if (engineer != nullptr && CBotGlobals::entityIsAlive(engineer) &&
			(CBotGlobals::entityOrigin(engineer) - getOrigin()).Length() <= 450.0f)
			return true;
	}
	// TODO 8.3: also wait briefly when a living human teammate with an engineer kit heals us on foot.
	EmpiresHumanFeel::HumanHealWaitInput in;
	in.enabled = rcbot_empires_buddy_wait.GetBool();
	in.valid = !busyOrCombat && m_pPlayerInfo->GetHealth() > 0;
	in.health = m_pPlayerInfo->GetHealth();
	in.maxHealth = m_pPlayerInfo->GetMaxHealth();
	if (in.enabled && in.valid && in.maxHealth > 0)
	{
		const int team = getTeam();
		const Vector myPos = getOrigin();
		const char* kitCls = KitName(team);
		float bestDist = EmpiresHumanFeel::kHumanHealReleaseDist;
		for (int i = 1; i <= gpGlobals->maxClients && i <= MAX_PLAYERS; ++i)
		{
			edict_t* p = engine->PEntityOfEntIndex(i);
			if (p == nullptr || p->IsFree() || p == m_pEdict || !EmpiresIsHuman(p))
				continue;
			IPlayerInfo* info = playerinfomanager->GetPlayerInfo(p);
			if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsInAVehicle() ||
				info->GetTeamIndex() != team || info->GetHealth() <= 0)
				continue;
			const Vector hPos = CBotGlobals::entityOrigin(p);
			const float d = (myPos - hPos).Length();
			if (d > bestDist)
				continue;
			const edict_t* curWep = CClassInterface::getCurrentWeapon(p);
			const bool holdingKit = curWep != nullptr && !curWep->IsFree() && curWep->GetClassName() != nullptr &&
				std::strcmp(curWep->GetClassName(), kitCls) == 0;
			Vector fwd;
			AngleVectors(info->GetAbsAngles(), &fwd);
			Vector toBot = (myPos + Vector(0, 0, 40.0f)) - (hPos + Vector(0, 0, 40.0f));
			if (toBot.Length() > 1.0f)
				toBot.NormalizeInPlace();
			bestDist = d;
			in.humanPresent = true;
			in.humanUserId = engine->GetPlayerUserId(p);
			in.humanDist = d;
			in.humanHoldingKit = holdingKit;
			in.humanLookDot = fwd.Dot(toBot);
		}
	}
	const int prevHuman = m_humanHealWait.humanUserId;
	const EmpiresHumanFeel::BuddyWaitEvent ev = m_humanHealWait.update(now, in);
	if (ev == EmpiresHumanFeel::BuddyWaitEvent::STARTED)
	{
		RCBOT_DIAG("[RCBOT2] heal human-patient-wait userid=%d human=%d hp=%d/%d dist=%.0f kit=%d\n",
			engine->GetPlayerUserId(m_pEdict), m_humanHealWait.humanUserId, in.health, in.maxHealth,
			in.humanDist, in.humanHoldingKit ? 1 : 0);
	}
	else if (ev != EmpiresHumanFeel::BuddyWaitEvent::NONE)
	{
		const char* reason = ev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_DONE ? "healed" :
			ev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_LEFT ? "human-left" :
			ev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_TIMEOUT ? "timeout" : "interrupted";
		RCBOT_DIAG("[RCBOT2] heal human-patient-end userid=%d human=%d reason=%s hp=%d/%d\n",
			engine->GetPlayerUserId(m_pEdict), prevHuman, reason, in.health, in.maxHealth);
	}
	return m_humanHealWait.active;
}

// Runs in modThink. The navmesh follower writes the move target every server frame
// (RCBotNavMeshProvider::Frame), so a stop alone did not hold (run 20261122-234053): give the
// route up once; getTasks stays out while waiting and the goal is picked again afterwards.
void CBotEmpires::tickEmpiresHealPatient()
{
	if (!empiresHealPatientWaiting())
	{
		if (m_heal.patientHeld)
			RCBOT_DIAG("[RCBOT2] heal patient-release userid=%d\n", engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1);
		m_heal.patientHeld = false;
		return;
	}
	if (!m_heal.patientHeld)
	{
		m_heal.patientHeld = true;
		if (m_navGoal.active)
			endEmpiresNavmeshGoal("drop", "heal-wait", 0.0f);
		cancelNavigationAttempt("heal-wait");
		if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
			m_pSchedules->freeMemory();
		RCBOT_DIAG("[RCBOT2] heal patient-wait userid=%d\n", engine->GetPlayerUserId(m_pEdict));
	}
	holdEmpiresHealPosition();
	if (m_humanHealWait.active && m_humanHealWait.humanUserId > 0)
	{
		if (edict_t* human = CBotGlobals::playerByUserId(m_humanHealWait.humanUserId))
			lookEmpiresHealTarget(Chest(human));
	}
}

// TODO K5 (human test 26.11.: NF_03 at 17 %, NF_06 at 3 % stood in the open): a badly hurt bot
// without an enemy in sight walks to the nearest team engineer and waits there; the engineer's own
// heal search (700 units, line of sight) then takes it and empiresHealPatientWaiting() holds it.
// Escalation: no approach for 8 s or no heal 12 s after arriving -> give up for 30 s.
void CBotEmpires::endEmpiresSeekMedic(const char* reason, float cooldown)
{
	if (m_seekMedic.userId >= 0)
	{
		const int hp = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetHealth() : -1;
		RCBOT_DIAG("[RCBOT2] seek-medic end userid=%d engineer=%d reason=%s hp=%d->%d secs=%.1f\n",
			engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, m_seekMedic.userId, reason,
			m_seekMedic.startHealth, hp, gpGlobals != nullptr ? gpGlobals->curtime - m_seekMedic.started : 0.0f);
		if (m_navGoal.active)
			endEmpiresNavmeshGoal("drop", "seek-medic", 0.0f);
		cancelNavigationAttempt("seek-medic");
		if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
			m_pSchedules->freeMemory();
	}
	m_seekMedic.userId = -1;
	m_seekMedic.nearSince = 0.0f;
	if (gpGlobals != nullptr)
		m_seekMedic.nextCheck = gpGlobals->curtime + cooldown;
}

void CBotEmpires::tickEmpiresSeekMedic()
{
	if (gpGlobals == nullptr || engine == nullptr || playerinfomanager == nullptr || m_pEdict == nullptr ||
		m_pPlayerInfo == nullptr)
		return;
	const float now = gpGlobals->curtime;
	const float threshold = rcbot_empires_seek_medic.GetFloat();
	const int health = m_pPlayerInfo->GetHealth(), maxHealth = m_pPlayerInfo->GetMaxHealth();
	// IsDead() stays false while a killed bot waits to respawn at 0 HP; the respawn must not count as healed.
	const bool dead = m_pPlayerInfo->IsDead() || m_pPlayerInfo->IsInAVehicle() || health <= 0;
	const bool enemy = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr;
	const int selfIndex = engine->IndexOfEdict(m_pEdict);
	const bool busy = commanderDutyBlocksSideTasks() ||
		(selfIndex > 0 && EmpiresLawlietBlocksSideTasks(getTeam(), selfIndex)) ||
		hasActiveHumanCommanderOrder() || hasActiveEmpiresMoveAnchor() ||
		EmpiresActionArbitration::BlocksMedicSeekWait(captureEmpiresActionOwnerSnapshot());
	if (m_seekMedic.userId >= 0)
	{
		if (dead || threshold <= 0.0f)
		{
			endEmpiresSeekMedic(dead ? "dead" : "off", 0.0f);
			return;
		}
		if (maxHealth > 0 && health * 100 >= maxHealth * 85)
		{
			endEmpiresSeekMedic("healed", 0.0f);
			return;
		}
		if (enemy || busy)
		{
			endEmpiresSeekMedic(enemy ? "enemy" : "busy", 5.0f);
			return;
		}
	}
	if (dead || threshold <= 0.0f || maxHealth <= 0 || m_heal.patientHeld)
		return;

	const int userId = engine->GetPlayerUserId(m_pEdict);
	const int team = getTeam();
	if (m_seekMedic.userId < 0)
	{
		if (now < m_seekMedic.nextCheck || static_cast<float>(health) >= threshold * static_cast<float>(maxHealth) ||
			enemy || busy || EmpiresLawlietBlocksSideTasks(team, engine->IndexOfEdict(m_pEdict)))
			return;
		m_seekMedic.nextCheck = now + 2.0f;
		edict_t* best = nullptr;
		float bestDist = 3000.0f;
		for (int i = 1; i <= gpGlobals->maxClients && i <= MAX_PLAYERS; ++i)
		{
			edict_t* player = engine->PEntityOfEntIndex(i);
			if (player == nullptr || player->IsFree() || player == m_pEdict)
				continue;
			IPlayerInfo* info = playerinfomanager->GetPlayerInfo(player);
			if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsInAVehicle() ||
				info->GetTeamIndex() != team || info->GetHealth() <= 0)
				continue;
			// Commanders in the CV often report IsInAVehicle()==false and m_hVehicle==-1 in Empires
			// (coast 20261128-230321: scout #5 ran twice to commander #3 in the CV and stalled 21 s).
			if (EmpiresVehiclePlayerVehicle(this, player) >= 0 || PlayerInCommanderMode(player))
				continue;
			int cls = -1;
			bool desired = false, known = false;
			const char* prop = nullptr;
			if (!readEmpiresClass(player, cls, desired, known, prop) || cls != EMP_CLASS_ENGINEER)
				continue;
			if (EmpiresIsEngibot(player))
				continue;
			const float d = (CBotGlobals::entityOrigin(player) - getOrigin()).Length();
			if (d < bestDist)
			{
				bestDist = d;
				best = player;
			}
		}
		if (best == nullptr)
		{
			RCBOT_DIAG("[RCBOT2] seek-medic none userid=%d hp=%d/%d\n", userId, health, maxHealth);
			m_seekMedic.nextCheck = now + 15.0f;
			return;
		}
		m_seekMedic.userId = engine->GetPlayerUserId(best);
		m_seekMedic.started = now;
		m_seekMedic.progressAt = now;
		m_seekMedic.bestDist = bestDist;
		m_seekMedic.nextNav = 0.0f;
		m_seekMedic.nearSince = 0.0f;
		m_seekMedic.startHealth = health;
		m_seekMedic.navGoal = Vector(0, 0, 0);
		RCBOT_DIAG("[RCBOT2] seek-medic start userid=%d engineer=%d hp=%d/%d dist=%.0f\n", userId,
			m_seekMedic.userId, health, maxHealth, bestDist);
		if (helpers != nullptr && EmpiresTryTacticalCallout(team, EmpiresHumanFeel::CalloutKind::NEED_MEDIC, now))
		{
			helpers->ClientCommand(m_pEdict, "emp_menu_command 31 base\n");
			RCBOT_DIAG("[RCBOT2] callout userid=%d kind=need-medic hp=%d/%d\n", userId, health, maxHealth);
		}
	}

	edict_t* engineer = CBotGlobals::playerByUserId(m_seekMedic.userId);
	if (engineer == nullptr || !CBotGlobals::entityIsAlive(engineer))
	{
		endEmpiresSeekMedic("engineer-gone", 2.0f);
		return;
	}
	IPlayerInfo* engInfo = playerinfomanager->GetPlayerInfo(engineer);
	if ((engInfo != nullptr && engInfo->IsInAVehicle()) || EmpiresVehiclePlayerVehicle(this, engineer) >= 0 ||
		PlayerInCommanderMode(engineer))
	{
		endEmpiresSeekMedic("engineer-in-vehicle", 2.0f);
		return;
	}
	const Vector goal = CBotGlobals::entityOrigin(engineer);
	const float dist = (goal - getOrigin()).Length();
	if (dist < m_seekMedic.bestDist - 48.0f)
	{
		m_seekMedic.bestDist = dist;
		m_seekMedic.progressAt = now;
	}
	// Close and visible: stop and let the engineer's heal search pick us up.
	if (dist <= 300.0f && CBotGlobals::isVisible(m_pEdict, getEyePosition(), goal + Vector(0, 0, 40.0f)))
	{
		if (m_seekMedic.nearSince <= 0.0f)
		{
			m_seekMedic.nearSince = now;
			RCBOT_DIAG("[RCBOT2] seek-medic arrive userid=%d engineer=%d dist=%.0f secs=%.1f\n", userId,
				m_seekMedic.userId, dist, now - m_seekMedic.started);
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "seek-medic", 0.0f);
			cancelNavigationAttempt("seek-medic-arrive");
			if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
				m_pSchedules->freeMemory();
		}
		m_seekMedic.progressAt = now;
		if (now - m_seekMedic.nearSince > 12.0f)
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=seek-medic stage=2 reason=no-heal userid=%d engineer=%d\n", userId,
				m_seekMedic.userId);
			endEmpiresSeekMedic("no-heal", 30.0f);
			return;
		}
		holdEmpiresHealPosition();
		lookEmpiresHealTarget(goal + Vector(0, 0, 40.0f));
		return;
	}
	m_seekMedic.nearSince = 0.0f;
	if (now - m_seekMedic.progressAt > 8.0f || now - m_seekMedic.started > 45.0f)
	{
		RCBOT_DIAG("[RCBOT2] stall-escalate who=seek-medic stage=1 reason=%s userid=%d engineer=%d dist=%.0f\n",
			now - m_seekMedic.started > 45.0f ? "timeout" : "no-approach", userId, m_seekMedic.userId, dist);
		endEmpiresSeekMedic("no-approach", 30.0f);
		return;
	}
	const bool idle = m_pSchedules->isEmpty();
	if (now >= m_seekMedic.nextNav && (idle || (goal - m_seekMedic.navGoal).Length2D() > 150.0f))
	{
		m_seekMedic.nextNav = now + 1.5f;
		m_seekMedic.navGoal = goal;
		if (m_navGoal.active)
			endEmpiresNavmeshGoal("drop", "seek-medic", 0.0f);
		cancelNavigationAttempt("seek-medic");
		if (!m_pSchedules->isEmpty())
			m_pSchedules->freeMemory();
		if (!requestNavigation(goal, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			endEmpiresSeekMedic("no-route", 30.0f);
	}
}
