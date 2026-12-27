#include "bot_empires.h"
#include "bot_empires_fire_line.h"
#include "bot_empires_tank_spot.h"
#include "bot_empires_goal_roam.h"
#include "bot_empires_capture_route_terminal.h"
#include "bot_empires_telemetry.h"
#include "bot_empires_team_director.h"
#include "bot_empires_world_snapshot.h"
#include "bot_empires_lawliet.h"
#include "bot_empires_seismic_logic.h"
#include "bot_globals.h"
#include "bot_buttons.h"
#include "bot_getprop.h"
#include "in_buttons.h"
#include "bot_mods.h"
#include "bot_navigator.h"
#include "bot_navmesh_api.h"
#include "bot_navmesh_provider.h"
#include "bot_schedule.h"
#include "bot_task.h"
#include "bot_waypoint.h"
#include "bot_waypoint_locations.h"
#include "bot_weapons.h"
#include "rcbot/logging.h"
#include "engine/IEngineTrace.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <cstdio>
#include <string>
#include "bot_cvars.h"

extern IServerGameEnts* servergameents;
int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player);
bool EmpiresVehicleAlive(const CBotEmpires* bot, const edict_t* vehicle);
bool EmpiresVehicleDamageTotal(const edict_t* e, float& out); // bot_empires_vehicle.cpp
bool EmpiresCapturePointOnMesh(const CEmpiresMod::CapturePointObservation& point);

namespace
{
constexpr float kEmpiresCaptureRejectedCooldown = 30.0f;
EmpiresTankSpot::HumanSpottedVehicleTable s_humanSpottedVehicles[4];

bool IsEmpiresVehicleClassName(const char* cls)
{
	return cls != nullptr &&
		(std::strcmp(cls, "emp_vehicle") == 0 ||
		 std::strcmp(cls, "prop_vehicle_jeep") == 0 ||
		 std::strcmp(cls, "emp_nf_commander") == 0 ||
		 std::strcmp(cls, "emp_imp_commander") == 0);
}

bool IsEmpiresCommandVehicleClassName(const char* cls)
{
	return cls != nullptr &&
		(std::strcmp(cls, "emp_nf_commander") == 0 ||
		 std::strcmp(cls, "emp_imp_commander") == 0);
}

edict_t* ResolveLiveEnemyVehicleFromCandidate(edict_t* cand, int enemyTeam)
{
	if (cand == nullptr || cand->IsFree() || engine == nullptr || gpGlobals == nullptr)
		return nullptr;
	const char* cls = cand->GetClassName();
	if (IsEmpiresVehicleClassName(cls))
	{
		if (CClassInterface::getTeam(cand) == enemyTeam && EmpiresVehicleAlive(nullptr, cand))
			return cand;
		return nullptr;
	}
	const int idx = engine->IndexOfEdict(cand);
	if (idx >= 1 && idx <= gpGlobals->maxClients && CClassInterface::getTeam(cand) == enemyTeam)
	{
		const int vehIdx = EmpiresVehiclePlayerVehicle(nullptr, cand);
		if (vehIdx > gpGlobals->maxClients && vehIdx < gpGlobals->maxEntities)
		{
			edict_t* veh = engine->PEntityOfEntIndex(vehIdx);
			if (veh != nullptr && !veh->IsFree() && IsEmpiresVehicleClassName(veh->GetClassName()) &&
				CClassInterface::getTeam(veh) == enemyTeam && EmpiresVehicleAlive(nullptr, veh))
				return veh;
		}
	}
	return nullptr;
}

class CTraceFilterHumanSpot : public CTraceFilter
{
public:
	CTraceFilterHumanSpot(const IHandleEntity* spotter, const IHandleEntity* spotterVehicle)
		: m_spotter(spotter), m_spotterVehicle(spotterVehicle)
	{
	}

	bool ShouldHitEntity(IHandleEntity* pServerEntity, int) override
	{
		return pServerEntity != m_spotter && pServerEntity != m_spotterVehicle;
	}

private:
	const IHandleEntity* m_spotter;
	const IHandleEntity* m_spotterVehicle;
};

edict_t* TraceCrosshairForEnemyVehicle(edict_t* spotter, int enemyTeam)
{
	if (spotter == nullptr || spotter->IsFree() || enginetrace == nullptr ||
		engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr ||
		servergameents == nullptr)
		return nullptr;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(spotter);
	if (info == nullptr || !info->IsConnected() || info->IsDead())
		return nullptr;

	QAngle viewAngles = info->GetLastUserCommand().viewangles;
	if (!viewAngles.IsValid())
		viewAngles = info->GetAbsAngles();
	Vector forward;
	AngleVectors(viewAngles, &forward);
	if (!forward.IsValid() || forward.LengthSqr() < 0.01f)
		return nullptr;

	const int ownVehIdx = EmpiresVehiclePlayerVehicle(nullptr, spotter);
	edict_t* ownVeh = (ownVehIdx > gpGlobals->maxClients && ownVehIdx < gpGlobals->maxEntities) ?
		engine->PEntityOfEntIndex(ownVehIdx) : nullptr;
	Vector eye = CBotGlobals::entityOrigin(spotter) + Vector(0.0f, 0.0f, ownVeh != nullptr ? 72.0f : 64.0f);
	if (ownVeh != nullptr && !ownVeh->IsFree())
		eye = CBotGlobals::entityOrigin(ownVeh) + Vector(0.0f, 0.0f, 72.0f);

	Ray_t ray;
	ray.Init(eye, eye + forward * 10000.0f);
	CTraceFilterHumanSpot filter(
		spotter->GetIServerEntity(),
		ownVeh != nullptr && !ownVeh->IsFree() ? ownVeh->GetIServerEntity() : nullptr);
	trace_t hit;
	// Match CEmpPlayer::ClientCommand crosshair trace mask (0x4600400b = MASK_SHOT | CONTENTS_GRATE).
	enginetrace->TraceRay(ray, EmpiresFireLine::kMaskEmpiresBullet, &filter, &hit);
	if (!hit.DidHit())
		return nullptr;

	if (hit.m_pEnt != nullptr)
	{
		edict_t* hitEdict = servergameents->BaseEntityToEdict(hit.m_pEnt);
		if (edict_t* direct = ResolveLiveEnemyVehicleFromCandidate(hitEdict, enemyTeam))
			return direct;
	}

	// Turret / cannon / vehicle attachment hit: resolve nearest live enemy vehicle touching endpos.
	edict_t* best = nullptr;
	float bestDistSqr = 150.0f * 150.0f;
	for (const EmpiresSnapshotVehicle& sv : GetEmpiresWorldSnapshot().vehicles)
	{
		if (sv.edict == nullptr || sv.edict->IsFree() || sv.team != enemyTeam || !sv.alive)
			continue;
		const float d2 = (sv.origin - hit.endpos).LengthSqr();
		if (d2 < bestDistSqr && EmpiresVehicleAlive(nullptr, sv.edict))
		{
			bestDistSqr = d2;
			best = sv.edict;
		}
	}
	return best;
}

void SyncAndPruneTeamSpottedVehicles(int friendlyTeam, float now)
{
	if ((friendlyTeam != EMP_TEAM_NF && friendlyTeam != EMP_TEAM_BE) || engine == nullptr || gpGlobals == nullptr)
		return;
	EmpiresTankSpot::HumanSpottedVehicleTable& table = s_humanSpottedVehicles[friendlyTeam];
	table.PruneExpired(now);
	for (int i = 0; i < EmpiresTankSpot::kMaxTeamSpots; ++i)
	{
		const EmpiresTankSpot::SpottedVehicleEntry& s = table.slots[i];
		if (!s.active)
			continue;
		const int entIndex = s.entIndex;
		edict_t* e = (entIndex > gpGlobals->maxClients && entIndex < gpGlobals->maxEntities) ?
			engine->PEntityOfEntIndex(entIndex) : nullptr;
		const bool validEdict = e != nullptr && !e->IsFree() && IsEmpiresVehicleClassName(e->GetClassName());
		const int liveSerial = validEdict ? e->m_NetworkSerialNumber : -1;
		const bool alive = validEdict && EmpiresVehicleAlive(nullptr, e);
		const int liveTeam = validEdict ? CClassInterface::getTeam(e) : 0;
		const Vector pos = validEdict ? CBotGlobals::entityOrigin(e) : Vector(0.0f, 0.0f, 0.0f);
		table.SyncLiveState(entIndex, liveSerial, alive, liveTeam, pos.x, pos.y, pos.z, now);
	}
}
} // namespace

void EmpiresRecordHumanVehicleSpot(edict_t* spotter, int targetEntIdx, int menuId)
{
	if (!rcbot_empires_human_tank_spot_priority.GetBool() || spotter == nullptr || spotter->IsFree() ||
		engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr)
		return;
	if (!EmpiresIsHuman(spotter))
		return;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(spotter);
	if (info == nullptr || !info->IsConnected() || info->IsDead())
		return;
	const int friendlyTeam = CClassInterface::getTeam(spotter);
	if (friendlyTeam != EMP_TEAM_NF && friendlyTeam != EMP_TEAM_BE)
		return;
	const int enemyTeam = (friendlyTeam == EMP_TEAM_NF) ? EMP_TEAM_BE : EMP_TEAM_NF;

	const char* source = "explicit";
	edict_t* veh = nullptr;
	if (targetEntIdx > 0 && targetEntIdx < gpGlobals->maxEntities)
		veh = ResolveLiveEnemyVehicleFromCandidate(engine->PEntityOfEntIndex(targetEntIdx), enemyTeam);
	if (veh == nullptr)
	{
		source = "crosshair";
		veh = TraceCrosshairForEnemyVehicle(spotter, enemyTeam);
	}
	if (veh == nullptr)
		return;

	const int vehIdx = engine->IndexOfEdict(veh);
	const int vehSerial = veh->m_NetworkSerialNumber;
	const Vector pos = CBotGlobals::entityOrigin(veh);
	const bool isCV = IsEmpiresCommandVehicleClassName(veh->GetClassName());
	const int spotterUid = engine->GetPlayerUserId(spotter);
	const float now = gpGlobals->curtime;
	if (s_humanSpottedVehicles[friendlyTeam].RecordSpot(
			vehIdx, vehSerial, enemyTeam, spotterUid, pos.x, pos.y, pos.z, isCV, now))
	{
		RCBOT_DIAG("[RCBOT2] human-tank-spot record team=%d spotter=%d menu=%d vehicle=%d serial=%d class=%s source=%s dist=%.0f\n",
			friendlyTeam, spotterUid, menuId, vehIdx, vehSerial,
			veh->GetClassName() != nullptr ? veh->GetClassName() : "?",
			source, (pos - CBotGlobals::entityOrigin(spotter)).Length2D());
	}
}

bool EmpiresIsVehicleHumanSpotted(int friendlyTeam, edict_t* vehicle)
{
	if (!rcbot_empires_human_tank_spot_priority.GetBool() || vehicle == nullptr || vehicle->IsFree() ||
		engine == nullptr || gpGlobals == nullptr ||
		(friendlyTeam != EMP_TEAM_NF && friendlyTeam != EMP_TEAM_BE))
		return false;
	const float now = gpGlobals->curtime;
	SyncAndPruneTeamSpottedVehicles(friendlyTeam, now);
	return s_humanSpottedVehicles[friendlyTeam].IsSpotted(
		engine->IndexOfEdict(vehicle), vehicle->m_NetworkSerialNumber, now);
}

void CBotEmpires::beginEmpiresCaptureRouteAttempt()
{
	// Diagnostic-only identity: route issuance already exists at every call
	// site below; this makes each issuance correlatable without changing the
	// schedule, retry budget, or objective ownership.
	++m_capture.routeAttemptGeneration;
	if (m_capture.routeAttemptGeneration == 0)
		++m_capture.routeAttemptGeneration;
	m_capture.routeIssuedTime = engine != nullptr ?
		engine->Time() : -1.0f;
}

bool CBotEmpires::requestEmpiresCaptureApproach()
{
{
	if (m_pSchedules == nullptr || !m_pSchedules->isEmpty() ||
		engine == nullptr || gpGlobals == nullptr || m_pController == nullptr)
		return false;

	CBotMod* pCurrentMod = CBotGlobals::getCurrentMod();
	if (pCurrentMod == nullptr || pCurrentMod->getBotType() != BOTTYPE_EMPIRES)
		return false;

	if (m_capture.approachIssued)
	{
		const Vector currentOrigin = getOrigin();
		const float remainingDistance = distanceFrom(m_capture.approachOrigin);
		if (remainingDistance <= 160.0f)
		{
			const float now = engine->Time();
			if (!m_capture.holdIssued)
			{
				m_capture.holdIssued = true;
				m_capture.holdDeadline = now + 60.0f;
				// Arrival moots any past combat interruption.
				m_capture.interruptionLatch.reset();
				// Arrival also moots an active recovery leg: reaching the
				// capture area proves the bot re-entered navigable space.
				if (m_capture.startAnchorRecovery.active)
				{
					recordEmpiresStartAnchorRecoveryEvent(
						"START_ANCHOR_RECOVERY_SUCCEEDED", "arrival",
						m_capture.startAnchorRecoveryStartOrigin,
						m_capture.startAnchorRecoveryStartTime,
						m_capture.startAnchorRecoveryWaypoint);
					m_capture.startAnchorRecovery.finish();
				}
				observeEmpiresRecoveryProgress("capture-hold-participation");
			}

			if (now < m_capture.holdDeadline)
			{
				reuseEmpiresRecoveryEpisode("capture-hold-schedule");
				CBotSchedule* pCaptureHoldSchedule = new CBotSchedule();
				pCaptureHoldSchedule->addTask(new CBotWaitTask(
					m_capture.holdDeadline - now));
				m_pSchedules->add(pCaptureHoldSchedule);
				logger->Log(LogLevel::INFO,
					"Empires gameplay objective=CAPTURE_HOLD started point=%d owner_userid=%d team=%d capture_generation=%llu capture_attempt=%llu curtime=%.3f remaining_distance=%.1f hold_seconds=%.1f reason=wait-for-natural-ownership",
					m_capture.approachPoint,
					engine->GetPlayerUserId(m_pEdict), getTeam(),
					static_cast<unsigned long long>(m_capture.objectiveGeneration),
					static_cast<unsigned long long>(m_capture.routeAttemptGeneration),
					gpGlobals != nullptr ? gpGlobals->curtime : 0.0f,
					remainingDistance,
					m_capture.holdDeadline - now);
				const std::string telemetryDetail =
					"point=" + std::to_string(m_capture.approachPoint) +
					";" + getEmpiresCombatCorrelation();
				EmpiresAnalysis::RecordBotEvent(this, "CAPTURE_HOLD", nullptr,
					telemetryDetail.c_str());
				return true;
			}
		}

		// The latch is one-shot: take it once per drained schedule and share
		// the value with the recovery, retry, and reject paths below so a
		// combat interruption is attributed exactly once.
		const bool combatLatchBefore =
			m_capture.interruptionLatch.interruptedByCombat;
		const int retryBefore = m_capture.approachRetries;
		const bool objectiveValidBefore =
			isEmpiresCaptureApproachPointStillValid();
		const bool captureDrainCombatResume =
			m_capture.interruptionLatch.takeCombatInterruption();
		// A drained start-anchor recovery leg either restored anchoring
		// (normal route re-issued inside) or failed (existing accounting
		// below takes over with the shared latch value).
		if (remainingDistance > 160.0f && m_capture.startAnchorRecovery.active &&
			tryFinishEmpiresStartAnchorRecovery(captureDrainCombatResume))
		{
			return true;
		}
		// A normal capture route can finish its schedule while the bot is still
		// far from the live capture origin. Reuse the same existing A*/MoveTo
		// route a small bounded number of times before allowing objective
		// arbitration to select again. This prevents schedule completion from
		// immediately selecting the same distant point in a tight loop without
		// adding a second planner or writing objective state.
		if (remainingDistance > 160.0f &&
			m_capture.routeWaypoint >= 0 &&
			m_capture.approachRetries <
				RCBotEmpiresCaptureRetry::kMaxCaptureRouteRetries)
		{
		// A combat interruption is not a route failure: resume the still
		// valid capture without spending retry budget. The marker is
		// one-shot; any later genuine stall consumes normally, and an
		// invalidated objective consumes exactly as before.
		const bool combatResume = captureDrainCombatResume;
		// A NO_START_ANCHOR zero-progress drain fails before any useful
		// route exists: re-issuing the identical route from the same
		// stationary position cannot succeed. Start one bounded re-anchor
		// leg instead, without touching the route retry budget.
		if (tryStartEmpiresStartAnchorRecovery(combatResume))
		{
			return true;
		}
			const bool consumeRetry =
				RCBotEmpiresCaptureRetry::ShouldConsumeCaptureRouteRetry(
					combatResume,
					combatResume ? objectiveValidBefore :
						true);
			if (consumeRetry)
			{
				++m_capture.approachRetries;
			}
		reuseEmpiresRecoveryEpisode("capture-alternate-approach");
		CBotSchedule* pRetrySchedule = new CBotSchedule();
		pRetrySchedule->addTask(new CFindPathTask(
			m_capture.routeWaypoint, LOOK_WAYPOINT));
		pRetrySchedule->addTask(new CMoveToTask(
			m_capture.approachOrigin));
		m_pSchedules->add(pRetrySchedule);
			m_capture.nextApproachProgressLogTime =
				gpGlobals->curtime + 3.0f;
			if (consumeRetry)
			{
				logger->Log(LogLevel::INFO,
					"Empires gameplay objective=CAPTURE_APPROACH retry point=%d owner_userid=%d retry=%d max_retries=2 remaining_distance=%.1f route_waypoint=%d reason=schedule-complete-before-arrival",
					m_capture.approachPoint,
					engine->GetPlayerUserId(m_pEdict),
					m_capture.approachRetries,
					remainingDistance, m_capture.routeWaypoint);
				const std::string telemetryDetail =
					"objective=capture;point=" +
					std::to_string(m_capture.approachPoint) +
					";route_waypoint=" +
					std::to_string(m_capture.routeWaypoint);
				EmpiresAnalysis::RecordBotEvent(this, "RETRY", nullptr,
					telemetryDetail.c_str());
		}
		// Diagnostic-only terminal event for this drain. Read-only. The
		// route-attempt timestamp updates after emission so this drain's
		// terminal (recorded before the re-issue) passes the attribution
		// gate; terminals from the new attempt gate against the new time.
		emitEmpiresCaptureRouteTerminal(combatResume, consumeRetry,
			consumeRetry ? "retry-consume" : "retry-resume",
			combatLatchBefore, objectiveValidBefore, retryBefore,
			m_capture.routeAttemptGeneration + 1);
		// Diagnostic-only route-attempt timestamp for terminal attribution.
		const std::uint64_t previousAttemptGeneration =
			m_capture.routeAttemptGeneration;
		beginEmpiresCaptureRouteAttempt();
		const char* reissueDecision = consumeRetry ? "RETRY" : "RESUME";
		const std::string reissueTelemetryDetail =
			"same_objective=1;previous_attempt_generation=" +
			std::to_string(previousAttemptGeneration) + ";decision=" +
			reissueDecision + ";" + getEmpiresCombatCorrelation();
		EmpiresAnalysis::RecordBotEvent(this,
			consumeRetry ? "CAPTURE_APPROACH_REISSUED" :
				"CAPTURE_APPROACH_RESUMED", nullptr,
			reissueTelemetryDetail.c_str());
		logger->Log(LogLevel::INFO,
			"Empires gameplay objective=CAPTURE_APPROACH %s point=%d owner_userid=%d team=%d capture_generation=%llu capture_attempt=%llu previous_attempt_generation=%llu curtime=%.3f same_objective=1 combat_resume=%d consume_retry=%d reason=schedule-complete-before-arrival",
			consumeRetry ? "reissued" : "resumed",
			m_capture.approachPoint,
			engine->GetPlayerUserId(m_pEdict), getTeam(),
			static_cast<unsigned long long>(m_capture.objectiveGeneration),
			static_cast<unsigned long long>(m_capture.routeAttemptGeneration),
			static_cast<unsigned long long>(previousAttemptGeneration),
			gpGlobals != nullptr ? gpGlobals->curtime : 0.0f,
			combatResume ? 1 : 0, consumeRetry ? 1 : 0);
		return true;
	}

		if (remainingDistance > 160.0f && m_capture.approachPoint >= 0)
		{
			// Diagnostic-only: the route drained before arrival and the retry
			// budget is exhausted (or the point is gone). Read-only event.
			// The latch was already taken once above; reuse the shared value.
			emitEmpiresCaptureRouteTerminal(captureDrainCombatResume, true,
				"reject", combatLatchBefore, objectiveValidBefore,
				retryBefore, 0);
			m_capture.rejectedPoint = m_capture.approachPoint;
			m_capture.rejectedUntil = engine->Time() +
				kEmpiresCaptureRejectedCooldown;
			logger->Log(LogLevel::INFO,
				"Empires gameplay objective=CAPTURE_APPROACH route-rejected point=%d owner_userid=%d remaining_distance=%.1f cooldown=%.1f reason=bounded-route-exhausted",
				m_capture.rejectedPoint,
				engine->GetPlayerUserId(m_pEdict), remainingDistance,
				kEmpiresCaptureRejectedCooldown);
			const std::string telemetryDetail =
				"capture-route-rejected;point=" +
				std::to_string(m_capture.rejectedPoint);
			EmpiresAnalysis::RecordBotEvent(this, "OBJECTIVE_FAILED", nullptr,
				telemetryDetail.c_str());
			EmpiresAnalysis::CorrelateNavigationSignal(this,
				RCBotNavigationExperience::Signal::CAPTURE_ROUTE_EXHAUSTED);
			observeEmpiresRecoveryDomainExhausted(
				"capture-route-recovery-exhausted");
		}

		logger->Log(LogLevel::INFO,
			"Empires gameplay objective=CAPTURE_APPROACH ended point=%d owner_userid=%d reason=schedule-complete current_origin=(%.1f %.1f %.1f) remaining_distance=%.1f",
			m_capture.approachPoint,
			engine->GetPlayerUserId(m_pEdict), currentOrigin.x, currentOrigin.y,
			currentOrigin.z, remainingDistance);
		m_capture.approachIssued = false;
		m_capture.holdIssued = false;
		m_capture.approachPoint = -1;
		m_capture.routeWaypoint = -1;
		m_capture.approachRetries = 0;
		m_capture.interruptionLatch.reset();
		clearEmpiresStartAnchorRecovery();
	m_capture.routeIssuedTime = -1.0f;
		m_capture.approachStartOrigin = vec3_origin;
		m_capture.nextApproachProgressLogTime = 0.0f;
		m_capture.holdDeadline = 0.0f;
	}

	if (engine->Time() < m_capture.nextApproachTime)
		return false;

	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	const CEmpiresMod* pEmpiresMod = static_cast<const CEmpiresMod*>(pCurrentMod);
	bool linearMapOrderingActive = !pEmpiresMod->getCapturePoints().empty();
	for (const CEmpiresMod::CapturePointObservation& point :
		pEmpiresMod->getCapturePoints())
	{
		if (!point.pointIndexKnown || !point.linearMapKnown || !point.linearMap)
		{
			linearMapOrderingActive = false;
			break;
		}
	}
	const CEmpiresMod::CapturePointObservation* pBest = nullptr;
	int bestRouteWaypoint = -1;
	Vector bestRouteWaypointOrigin = vec3_origin;
	Vector bestFinalOrigin = vec3_origin;
	bool bestUsesNearestWaypoint = false;
	float bestDistance = INFINITE_DISTANCE;
	for (const CEmpiresMod::CapturePointObservation& point :
		pEmpiresMod->getCapturePoints())
	{
		if (!point.pointIndexKnown || !point.originKnown)
			continue;
		if (isEmpiresCaptureCandidateSuppressed(point.pointIndex))
			continue;
		if (point.pointIndex == m_capture.rejectedPoint &&
			engine->Time() < m_capture.rejectedUntil)
		{
			logger->Log(LogLevel::INFO,
				"Empires gameplay objective=CAPTURE_APPROACH route-skipped point=%d owner_userid=%d cooldown_remaining=%.1f reason=route-failure-cooldown",
				point.pointIndex, engine->GetPlayerUserId(m_pEdict),
				m_capture.rejectedUntil - engine->Time());
			continue;
		}

		const int ownStatus = team == EMP_TEAM_NF ? point.nfStatus : point.beStatus;
		const bool ownStatusKnown = team == EMP_TEAM_NF ?
			point.nfStatusKnown : point.beStatusKnown;
		const int opposingStatus = team == EMP_TEAM_NF ? point.beStatus : point.nfStatus;
		const bool opposingStatusKnown = team == EMP_TEAM_NF ?
			point.beStatusKnown : point.nfStatusKnown;
		const int teamCappable = team == EMP_TEAM_NF ?
			point.nfCappable : point.beCappable;
		const bool teamCappableKnown = team == EMP_TEAM_NF ?
			point.nfCappableKnown : point.beCappableKnown;
		if (teamCappableKnown && teamCappable == 0)
			continue;
		// Prefer the authoritative owner property over the UI status fields.
		// A point is a valid current/front-line target only when Empires marks it
		// cappable for this team and it is neutral or owned by the opposing team.
		// This prevents selecting an already-owned or behind-front point merely
		// because its entity remains present in the map.
		if (point.teamOwnerKnown)
		{
			const int opposingTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
			if (point.teamOwner != 1 && point.teamOwner != team &&
				point.teamOwner != opposingTeam)
				continue;
			if (point.teamOwner == team)
				continue;
		}
		else if (!ownStatusKnown ||
			(opposingStatusKnown && ownStatus == 1 && opposingStatus == 0))
		{
			continue;
		}

		int routeWaypoint = -1;
		Vector routeWaypointOrigin = vec3_origin;
		Vector finalOrigin = point.origin;
		bool usesNearestWaypoint = false;
		if (point.captureWaypointKnown && point.captureWaypoint >= 0)
		{
			routeWaypoint = point.captureWaypoint;
			routeWaypointOrigin = point.captureWaypointOrigin;
			// The waypoint is already inside the live capture brush.  Do not
			// leave the navigable volume by steering toward the brush center.
			finalOrigin = point.captureWaypointOrigin;
		}
		else if (point.waypointAssociationKnown && point.nearestWaypoint >= 0)
		{
			CWaypoint* pNearestWaypoint = CWaypoints::getWaypoint(point.nearestWaypoint);
			if (pNearestWaypoint == nullptr)
				continue;
			routeWaypoint = point.nearestWaypoint;
			routeWaypointOrigin = pNearestWaypoint->getOrigin();
			usesNearestWaypoint = true;
			if (point.groundApproachKnown)
				finalOrigin = point.groundApproachOrigin;
		}
		else
		{
			continue;
		}

		const float distance = distanceFrom(finalOrigin);
		bool betterCandidate = pBest == nullptr || distance < bestDistance;
		if (linearMapOrderingActive && pBest != nullptr)
		{
			const bool advancesLinearFront = team == EMP_TEAM_NF ?
				point.pointIndex < pBest->pointIndex :
				point.pointIndex > pBest->pointIndex;
			betterCandidate = advancesLinearFront ||
				(point.pointIndex == pBest->pointIndex && distance < bestDistance);
		}
		if (betterCandidate)
		{
			pBest = &point;
			bestRouteWaypoint = routeWaypoint;
			bestRouteWaypointOrigin = routeWaypointOrigin;
			bestFinalOrigin = finalOrigin;
			bestUsesNearestWaypoint = usesNearestWaypoint;
			bestDistance = distance;
		}
	}

	if (pBest == nullptr)
		return false;

	const std::string captureSubject =
		std::to_string(pBest->pointIndex);
	const RCBotRecovery::RecoveryEpisodeIdentity& currentEpisode =
		getRecoveryEpisodeIdentity();
	const bool sameCaptureObjective = currentEpisode.IsActive() &&
		currentEpisode.domain == RCBotRecovery::Domain::CAPTURE &&
		currentEpisode.subjectId == captureSubject;
	if (!sameCaptureObjective)
	{
		++m_capture.objectiveGeneration;
		if (m_capture.objectiveGeneration == 0)
			++m_capture.objectiveGeneration;
	}
	const std::uint64_t captureGeneration = sameCaptureObjective ?
		currentEpisode.domainGeneration : m_capture.objectiveGeneration;
	ensureEmpiresRecoveryEpisode(RCBotRecovery::Domain::CAPTURE,
		captureSubject.c_str(), captureGeneration, "capture-objective-selected");

	// Prefer a waypoint inside the capture volume.  If the current capture
	// point has no such waypoint, use the nearest graph waypoint as the route
	// anchor and keep the actual capture-volume origin as the final direct leg.
	// This preserves the existing RCBot2 pathing while allowing the bot to
	// enter valid capture brushes that are not themselves waypointed.
	CBotSchedule* pCaptureSchedule = new CBotSchedule();
	pCaptureSchedule->addTask(new CFindPathTask(bestRouteWaypoint, LOOK_WAYPOINT));
	CMoveToTask* pCaptureApproach = new CMoveToTask(bestFinalOrigin);
	if (bestUsesNearestWaypoint)
	{
		// The final leg starts at a valid graph waypoint but may need to clear
		// the waypoint's collision geometry before entering the capture brush.
		// Do not let a transient Euclidean-distance increase complete the
		// fallback route before the bot reaches the live capture origin.
		pCaptureApproach->ignoreDistanceIncrease();
	}
	pCaptureSchedule->addTask(pCaptureApproach);
	m_pSchedules->add(pCaptureSchedule);
	m_capture.approachIssued = true;
	m_capture.holdIssued = false;
	m_capture.approachPoint = pBest->pointIndex;
	m_recovery.capturePoint = pBest->pointIndex;
	m_capture.routeWaypoint = bestRouteWaypoint;
	m_capture.approachRetries = 0;
	m_capture.interruptionLatch.reset();
	clearEmpiresStartAnchorRecovery();
	beginEmpiresCaptureRouteAttempt();
	m_capture.approachOrigin = bestFinalOrigin;
	m_capture.approachStartOrigin = getOrigin();
	m_capture.nextApproachTime = engine->Time() + 15.0f;
	m_capture.nextApproachProgressLogTime = gpGlobals->curtime + 3.0f;
	m_capture.holdDeadline = 0.0f;
	const std::string telemetryDetail =
		"capture-point=" + std::to_string(pBest->pointIndex) +
		";route_waypoint=" + std::to_string(bestRouteWaypoint) +
		";" + getEmpiresCombatCorrelation();
	EmpiresAnalysis::RecordBotEvent(this, "OBJECTIVE_SELECTED", nullptr,
		telemetryDetail.c_str());
	EmpiresAnalysis::RecordBotEvent(this, "CAPTURE_STARTED", nullptr,
		telemetryDetail.c_str());
	logger->Log(LogLevel::INFO,
		"Empires gameplay objective=CAPTURE_APPROACH started owner_userid=%d team=%d point=%d capture_generation=%llu capture_attempt=%llu curtime=%.3f own_status=%d team_owner=%d team_owner_known=%d team_cappable=%d team_cappable_known=%d capture_waypoint=%d capture_waypoint_origin=(%.1f %.1f %.1f) distance=%.1f route=CBot2_CFindPathTask(capture-waypoint)+CBot2_CMoveToTask(capture-waypoint-origin) action=physical-capture-deferred route_mode=%s selection_mode=%s target_origin=(%.1f %.1f %.1f)",
		engine->GetPlayerUserId(m_pEdict), team, pBest->pointIndex,
		static_cast<unsigned long long>(m_capture.objectiveGeneration),
		static_cast<unsigned long long>(m_capture.routeAttemptGeneration),
		gpGlobals->curtime,
		team == EMP_TEAM_NF ? pBest->nfStatus : pBest->beStatus,
		pBest->teamOwner, pBest->teamOwnerKnown ? 1 : 0,
		team == EMP_TEAM_NF ? pBest->nfCappable : pBest->beCappable,
		team == EMP_TEAM_NF ? pBest->nfCappableKnown : pBest->beCappableKnown,
		bestRouteWaypoint,
		bestUsesNearestWaypoint ? bestRouteWaypointOrigin.x : bestFinalOrigin.x,
		bestUsesNearestWaypoint ? bestRouteWaypointOrigin.y : bestFinalOrigin.y,
		bestUsesNearestWaypoint ? bestRouteWaypointOrigin.z : bestFinalOrigin.z,
		bestDistance,
		bestUsesNearestWaypoint ? "nearest-waypoint-plus-capture-origin" : "capture-waypoint",
		linearMapOrderingActive ? "linear-point-order" : "nearest-route-distance",
		bestFinalOrigin.x, bestFinalOrigin.y, bestFinalOrigin.z);
	return true;
}

}

void CBotEmpires::emitEmpiresCaptureRouteTerminal(const bool combatResume,
	const bool consumeRetry, const char* decision,
	const bool combatLatchBefore, const bool objectiveValidBefore,
	const int retryBefore, const std::uint64_t nextAttemptGeneration)
{
	// Diagnostic-only read of already-recorded state. Must not change retry,
	// latch, navigation, movement, stuck, recovery, or cooldown state.
	const Vector currentOrigin = getOrigin();
	const float remainingDistance = distanceFrom(m_capture.approachOrigin);
	const float displacementSinceIssue =
		(currentOrigin - m_capture.approachStartOrigin).Length();

	// Attribute the per-bot task terminal only when it was recorded since
	// the current route attempt was issued. Older terminals (including any
	// combat-task terminal when combatResume is set) must not be mistaken
	// for this route's drain cause: combat preemption is attributed via the
	// latch (combatResume), which takes precedence over the slot.
	const TaskTerminalNote terminalNote = lastTaskTerminal();
	const bool terminalFresh =
		m_capture.routeIssuedTime >= 0.0f &&
		terminalNote.time >= m_capture.routeIssuedTime;
	const TaskTerminalCause rawCause = terminalFresh ?
		terminalNote.cause : TaskTerminalCause::UNKNOWN;
	const int terminalTaskWaypoint = terminalFresh ? terminalNote.waypoint : -1;
	namespace CaptureTerminal = RCBotEmpiresCaptureRouteTerminal;
	const CaptureTerminal::RouteTerminal routeTerminal =
		combatResume ? CaptureTerminal::RouteTerminal::UNKNOWN :
		CaptureTerminal::MapTaskTerminalCause(rawCause);
	const CaptureTerminal::ZeroProgressCause suggestedCause =
		combatResume ? CaptureTerminal::ZeroProgressCause::H_OTHER :
		CaptureTerminal::SuggestCauseForTerminal(routeTerminal);

	const char* providerName = "intent-inactive";
	if (hasActiveNavigationIntent())
	{
		switch (getNavigationIntent().provider)
		{
		case RCBotNavigation::Provider::WAYPOINT:
			providerName = "WAYPOINT";
			break;
		case RCBotNavigation::Provider::NAVMESH:
			providerName = "NAVMESH";
			break;
		case RCBotNavigation::Provider::LOCAL_EXPLORER:
			providerName = "LOCAL_EXPLORER";
			break;
		case RCBotNavigation::Provider::BUILDING_RELATIVE:
			providerName = "BUILDING_RELATIVE";
			break;
		case RCBotNavigation::Provider::UNKNOWN:
		default:
			providerName = "UNKNOWN";
			break;
		}
	}

	const bool stuckLatched = hasLatchedMoveFailure();
	const float stuckDeadlineIn =
		m_fWaypointStuckTime > 0.0f ?
		m_fWaypointStuckTime - engine->Time() : 0.0f;
	const RCBotRecovery::RecoveryEpisodeIdentity& recoveryIdentity =
		getRecoveryEpisodeIdentity();
	const bool recoveryActive = recoveryIdentity.IsActive();
	const int retryBeforeValue = retryBefore >= 0 ? retryBefore :
		m_capture.approachRetries;

	logger->Log(LogLevel::INFO,
		"Empires gameplay objective=CAPTURE_ROUTE_TERMINAL point=%d owner_userid=%d owner_team=%d capture_generation=%llu capture_attempt=%llu curtime=%.3f retry=%d retry_before=%d retry_after=%d decision=%s combat_latch_before=%d capture_valid_before=%d combat_resume=%d consume_retry=%d next_attempt_generation=%llu remaining_distance=%.1f displacement_since_issue=%.1f route_waypoint=%d terminal_task_waypoint=%d task_cause=%s route_terminal=%s suggested=%s provider=%s stuck_latched=%d stuck_deadline_in=%.1f recovery_active=%d recovery_domain=%s",
		m_capture.approachPoint,
		engine->GetPlayerUserId(m_pEdict),
		getTeam(),
		static_cast<unsigned long long>(m_capture.objectiveGeneration),
		static_cast<unsigned long long>(m_capture.routeAttemptGeneration),
		gpGlobals != nullptr ? gpGlobals->curtime : 0.0f,
		m_capture.approachRetries, retryBeforeValue,
		m_capture.approachRetries, decision,
		combatLatchBefore ? 1 : 0, objectiveValidBefore ? 1 : 0,
		combatResume ? 1 : 0, consumeRetry ? 1 : 0,
		static_cast<unsigned long long>(nextAttemptGeneration),
		remainingDistance, displacementSinceIssue,
		m_capture.routeWaypoint, terminalTaskWaypoint,
		TaskTerminalCauseName(rawCause),
		CaptureTerminal::RouteTerminalName(routeTerminal),
		CaptureTerminal::ZeroProgressCauseName(suggestedCause),
		providerName, stuckLatched ? 1 : 0, stuckDeadlineIn,
		recoveryActive ? 1 : 0,
		RCBotRecovery::DomainName(recoveryIdentity.domain));
	const std::string detail =
		"capture-route-terminal;point=" +
		std::to_string(m_capture.approachPoint) +
		";retry=" + std::to_string(m_capture.approachRetries) +
		";decision=" + (decision != nullptr ? decision : "unknown") +
		";combat_resume=" + std::to_string(combatResume ? 1 : 0) +
		";consume_retry=" + std::to_string(consumeRetry ? 1 : 0) +
		";remaining=" + std::to_string(remainingDistance) +
		";displacement=" + std::to_string(displacementSinceIssue) +
		";route_waypoint=" + std::to_string(m_capture.routeWaypoint) +
		";task_waypoint=" + std::to_string(terminalTaskWaypoint) +
		";task_cause=" + TaskTerminalCauseName(rawCause) +
		";route_terminal=" + CaptureTerminal::RouteTerminalName(routeTerminal) +
		";suggested=" + CaptureTerminal::ZeroProgressCauseName(suggestedCause) +
		";provider=" + providerName +
		";stuck=" + std::to_string(stuckLatched ? 1 : 0) +
		";recovery=" + std::to_string(recoveryActive ? 1 : 0) + ";" +
		RCBotEmpiresCombatTelemetry::FormatRetryAccounting(
			combatLatchBefore, objectiveValidBefore, retryBeforeValue,
			m_capture.approachRetries, combatResume, consumeRetry) +
		";attempt_generation=" +
		std::to_string(m_capture.routeAttemptGeneration) +
		";next_attempt_generation=" +
		std::to_string(nextAttemptGeneration) + ";" +
		getEmpiresCombatCorrelation();
	EmpiresAnalysis::RecordBotEvent(this, "CAPTURE_ROUTE_TERMINAL", nullptr,
		detail.c_str());
}

RouteAnchorStatus CBotEmpires::probeEmpiresCaptureRouteAnchors()
{
	if (m_pNavigator == nullptr || m_capture.routeWaypoint < 0)
		return RouteAnchorStatus::READY;
	return m_pNavigator->prepareRouteAnchors(getOrigin(),
		m_capture.approachOrigin, m_capture.routeWaypoint);
}

void CBotEmpires::recordEmpiresStartAnchorRecoveryEvent(const char* eventName,
	const char* reason, const Vector& startOrigin, const float startTime,
	const int reentryWaypoint)
{
	namespace StartRecovery = RCBotEmpiresStartAnchorRecovery;
	const Vector endOrigin = getOrigin();
	const float displacement = (endOrigin - startOrigin).Length();
	const float duration = startTime >= 0.0f && engine != nullptr ?
		engine->Time() - startTime : 0.0f;
	const RouteAnchorStatus anchorStatus = probeEmpiresCaptureRouteAnchors();
	logger->Log(LogLevel::INFO,
		"Empires gameplay %s point=%d owner_userid=%d attempt=%d reason=%s start=(%.1f %.1f %.1f) end=(%.1f %.1f %.1f) displacement=%.1f duration=%.1f reentry_waypoint=%d anchor=%s",
		eventName, m_capture.approachPoint,
		engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
		m_capture.startAnchorRecovery.attemptsUsedFor(
			m_capture.approachPoint),
		reason != nullptr ? reason : "unspecified",
		startOrigin.x, startOrigin.y, startOrigin.z,
		endOrigin.x, endOrigin.y, endOrigin.z,
		displacement, duration, reentryWaypoint,
		routeAnchorStatusName(anchorStatus));
	char detail[512];
	snprintf(detail, sizeof(detail),
		"start-anchor-recovery;event=%s;point=%d;userid=%d;attempt=%d;reason=%s;start=(%.1f %.1f %.1f);end=(%.1f %.1f %.1f);displacement=%.1f;duration=%.1f;reentry_waypoint=%d;anchor=%s",
		eventName, m_capture.approachPoint,
		engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
		m_capture.startAnchorRecovery.attemptsUsedFor(
			m_capture.approachPoint),
		reason != nullptr ? reason : "unspecified",
		startOrigin.x, startOrigin.y, startOrigin.z,
		endOrigin.x, endOrigin.y, endOrigin.z,
		displacement, duration, reentryWaypoint,
		routeAnchorStatusName(anchorStatus));
	EmpiresAnalysis::RecordBotEvent(this, eventName, nullptr, detail);
}

bool CBotEmpires::tryStartEmpiresStartAnchorRecovery(const bool combatResume)
{
	namespace StartRecovery = RCBotEmpiresStartAnchorRecovery;
	if (combatResume || m_capture.approachPoint < 0 ||
		m_capture.routeWaypoint < 0 || m_pNavigator == nullptr ||
		engine == nullptr)
	{
		return false;
	}
	// Attribute the per-bot task terminal exactly like the terminal event:
	// only a terminal recorded since the current route attempt was issued
	// may gate this decision.
	const TaskTerminalNote terminalNote = lastTaskTerminal();
	const bool anchorNotReady = m_capture.routeIssuedTime >= 0.0f &&
		terminalNote.time >= m_capture.routeIssuedTime &&
		terminalNote.cause == TaskTerminalCause::FIND_PATH_ANCHOR_NOT_READY;
	if (!anchorNotReady)
		return false;
	// Read-only re-probe at drain time: only a start-side failure (the
	// bot's own position has no usable anchor) triggers recovery.
	// Destination-side failures keep existing accounting.
	if (probeEmpiresCaptureRouteAnchors() !=
		RouteAnchorStatus::NO_START_ANCHOR)
	{
		return false;
	}
	if (!isEmpiresCaptureApproachPointStillValid())
		return false;
	const Vector currentOrigin = getOrigin();
	const float displacementSinceIssue =
		(currentOrigin - m_capture.approachStartOrigin).Length();
	if (StartRecovery::DecideCaptureDrainAction(false, true, true, true,
		displacementSinceIssue,
		m_capture.startAnchorRecovery.attemptsUsedFor(
			m_capture.approachPoint)) !=
		StartRecovery::DrainAction::START_RECOVERY)
	{
		return false;
	}
	// Re-entry target: the nearest team-usable graph waypoint. Walking its
	// direct leg moves the bot back toward graph coverage so normal route
	// anchoring can work again. The destination capture waypoint is never
	// excluded or replaced.
	const int reentryWaypoint = CWaypointLocations::NearestWaypoint(
		currentOrigin, StartRecovery::kMaxStartAnchorReentryDistance, -1,
		false, false, true, nullptr, false, getTeam(), false);
	CWaypoint* pReentryWaypoint = reentryWaypoint >= 0 ?
		CWaypoints::getWaypoint(reentryWaypoint) : nullptr;
	if (pReentryWaypoint == nullptr)
		return false;
	m_capture.startAnchorRecovery.begin(m_capture.approachPoint);
	m_capture.startAnchorRecoveryWaypoint = reentryWaypoint;
	m_capture.startAnchorRecoveryStartOrigin = currentOrigin;
	m_capture.startAnchorRecoveryStartTime = engine->Time();
	recordEmpiresStartAnchorRecoveryEvent("START_ANCHOR_RECOVERY_STARTED",
		"no-start-anchor", currentOrigin,
		m_capture.startAnchorRecoveryStartTime, reentryWaypoint);
	// Reuse the existing dormant direct-fallback pairing: the armed
	// CFindPathTask completes via FIND_PATH_DIRECT_FALLBACK when its
	// preflight still finds no start anchor, leaving the trailing
	// CMoveToTask alive as the bounded direct re-entry leg (arrival,
	// stuck-sentinel, and no-progress guards unchanged).
	reuseEmpiresRecoveryEpisode("capture-start-anchor-recovery");
	CBotSchedule* pRecoverySchedule = new CBotSchedule();
	CFindPathTask* pReanchorTask =
		new CFindPathTask(reentryWaypoint, LOOK_WAYPOINT);
	pReanchorTask->fallbackToDirectOnFailure();
	pRecoverySchedule->addTask(pReanchorTask);
	CMoveToTask* pReentryLeg =
		new CMoveToTask(pReentryWaypoint->getOrigin());
	// The re-entry walk may skirt collision geometry around the waypoint;
	// do not let a transient Euclidean-distance increase complete the leg
	// before the bot reaches graph coverage (same rationale as the capture
	// final leg).
	pReentryLeg->ignoreDistanceIncrease();
	pRecoverySchedule->addTask(pReentryLeg);
	m_pSchedules->add(pRecoverySchedule);
	// Diagnostic-only terminal for this drain. Read-only; the route-attempt
	// timestamp updates after emission so the recovery leg's own terminal
	// attributes to the new attempt. No retry budget consumed: no useful
	// capture route existed to retry.
	emitEmpiresCaptureRouteTerminal(combatResume, false,
		"start-anchor-recovery");
	beginEmpiresCaptureRouteAttempt();
	m_capture.nextApproachProgressLogTime = gpGlobals->curtime + 3.0f;
	return true;
}

bool CBotEmpires::tryFinishEmpiresStartAnchorRecovery(const bool combatResume)
{
	namespace StartRecovery = RCBotEmpiresStartAnchorRecovery;
	const int point = m_capture.approachPoint;
	const bool pointValid = isEmpiresCaptureApproachPointStillValid();
	const RouteAnchorStatus anchorStatus = probeEmpiresCaptureRouteAnchors();
	if (StartRecovery::ShouldReissueNormalRouteAfterRecovery(combatResume,
		pointValid, anchorStatus == RouteAnchorStatus::READY))
	{
		m_capture.startAnchorRecovery.finish();
		recordEmpiresStartAnchorRecoveryEvent(
			"START_ANCHOR_RECOVERY_SUCCEEDED", "anchor-ready",
			m_capture.startAnchorRecoveryStartOrigin,
			m_capture.startAnchorRecoveryStartTime,
			m_capture.startAnchorRecoveryWaypoint);
		// Anchors resolve again: re-issue the normal capture route. This is
		// the first genuine route attempt for this approach (the failed
		// preflight never built one), so it consumes no retry budget.
		// Construction mirrors the existing retry schedule exactly.
		reuseEmpiresRecoveryEpisode(
			"capture-approach-after-start-anchor-recovery");
		CBotSchedule* pCaptureSchedule = new CBotSchedule();
		pCaptureSchedule->addTask(new CFindPathTask(
			m_capture.routeWaypoint, LOOK_WAYPOINT));
		pCaptureSchedule->addTask(new CMoveToTask(
			m_capture.approachOrigin));
		m_pSchedules->add(pCaptureSchedule);
		emitEmpiresCaptureRouteTerminal(combatResume, false,
			"recovery-reissue");
		beginEmpiresCaptureRouteAttempt();
		m_capture.nextApproachProgressLogTime =
			gpGlobals->curtime + 3.0f;
		logger->Log(LogLevel::INFO,
			"Empires gameplay objective=CAPTURE_APPROACH recovery-reissue point=%d owner_userid=%d route_waypoint=%d reason=start-anchor-recovered",
			point, engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
			m_capture.routeWaypoint);
		return true;
	}
	const char* reason = combatResume ? "combat-interrupted" :
		(!pointValid ? "objective-invalid" :
		routeAnchorStatusName(anchorStatus));
	recordEmpiresStartAnchorRecoveryEvent("START_ANCHOR_RECOVERY_FAILED",
		reason, m_capture.startAnchorRecoveryStartOrigin,
		m_capture.startAnchorRecoveryStartTime,
		m_capture.startAnchorRecoveryWaypoint);
	// Attempts stay consumed for this point: the next drain falls through
	// to existing bounded retry/reject accounting and can never re-enter
	// recovery for the same capture context.
	m_capture.startAnchorRecovery.finish();
	return false;
}

bool CBotEmpires::isEmpiresCaptureApproachPointStillValid()
{
	if (m_capture.approachPoint < 0)
		return false;

	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	if (isEmpiresCaptureCandidateSuppressed(m_capture.approachPoint))
		return false;

	if (m_capture.approachPoint == m_capture.rejectedPoint &&
		engine != nullptr && engine->Time() < m_capture.rejectedUntil)
		return false;

	// Mirror the selection skip predicates: a held point that this team could
	// no longer select (uncappable, owned, or gone from observations) must
	// not be preserved merely because combat removed the schedule. An
	// unknown point likewise falls through to normal retry accounting.
	CBotMod* pCurrentMod = CBotGlobals::getCurrentMod();
	if (pCurrentMod == nullptr || pCurrentMod->getBotType() != BOTTYPE_EMPIRES)
		return false;
	const CEmpiresMod* pEmpiresMod =
		static_cast<const CEmpiresMod*>(pCurrentMod);
	for (const CEmpiresMod::CapturePointObservation& point :
		pEmpiresMod->getCapturePoints())
	{
		if (!point.pointIndexKnown ||
			point.pointIndex != m_capture.approachPoint)
			continue;
		if (team == EMP_TEAM_NF)
		{
			if (point.nfCappableKnown && point.nfCappable == 0)
				return false;
		}
		else if (point.beCappableKnown && point.beCappable == 0)
			return false;
		if (point.teamOwnerKnown)
		{
			const int opposingTeam = team == EMP_TEAM_NF ?
				EMP_TEAM_BE : EMP_TEAM_NF;
			if (point.teamOwner != 1 && point.teamOwner != team &&
				point.teamOwner != opposingTeam)
				return false;
			if (point.teamOwner == team)
				return false;
			return true;
		}
		const bool ownStatusKnown = team == EMP_TEAM_NF ?
			point.nfStatusKnown : point.beStatusKnown;
		const int ownStatus = team == EMP_TEAM_NF ?
			point.nfStatus : point.beStatus;
		const bool opposingStatusKnown = team == EMP_TEAM_NF ?
			point.beStatusKnown : point.nfStatusKnown;
		const int opposingStatus = team == EMP_TEAM_NF ?
			point.beStatus : point.nfStatus;
		if (!ownStatusKnown ||
			(opposingStatusKnown && ownStatus == 1 && opposingStatus == 0))
			return false;
		return true;
	}
	return false;
}

// ---------------------------------------------------------------------------
// Goal-Roam replacement for maps without waypoints.  Only used when
// CWaypoints::numWaypoints() == 0; targets come from map entities and are
// reached through the navmesh provider.  One target at a time: it is kept
// until arrival, failure or timeout, then the next one is chosen.  Failed
// targets are avoided for a while, and teammates are spread over the
// candidate list by their rank within the team.
// ---------------------------------------------------------------------------
namespace
{
	enum EmpiresNavGoalType
	{
		NAVGOAL_REPAIR = 0,   // Engineer: own damaged or unfinished building
		NAVGOAL_DEFEND,
		NAVGOAL_CAPTURE,
		NAVGOAL_RESOURCE,
		NAVGOAL_BUILDING,
		NAVGOAL_COMMANDER,
		NAVGOAL_TYPES
	};

	const char* empiresNavGoalTypeName(const int type)
	{
		switch (type)
		{
		case NAVGOAL_REPAIR: return "repair";
		case NAVGOAL_DEFEND: return "defend";
		case NAVGOAL_CAPTURE: return "capture";
		case NAVGOAL_RESOURCE: return "resource";
		case NAVGOAL_BUILDING: return "building";
		case NAVGOAL_COMMANDER: return "commander";
		default: return "none";
		}
	}

	float empiresNavGoalArriveRadius(const int type)
	{
		switch (type)
		{
		case NAVGOAL_REPAIR: return 40.0f;   // stand point next to the building
		case NAVGOAL_CAPTURE: return 90.0f;  // coast 20261128-230321: 150 left bots outside the cap trigger
		case NAVGOAL_DEFEND: return 250.0f;
		case NAVGOAL_RESOURCE: return rcbot_empires_ref_standoff.GetFloat() > 0.0f ? 100.0f : 200.0f;
		default: return 300.0f; // building/commander origins sit inside solids
		}
	}

	constexpr float kNavGoalCaptureHold = 30.0f;   // game seconds on a cap point
	// rcbot_empires_defend_patrol: a defend/sector spot is held this long, then the next pick walks to another
	// spot around it (crossroads 165502: 52 defend-holds of 30 s, arrivals 0-1.5 s after the pick because the
	// 250 arrive radius covered most of the 120-420 sector ring; 1683 s idle in the match).
	constexpr float kNavGoalDefendPatrolHold = 12.0f;
	constexpr float kNavGoalDefendPatrolRadius = 100.0f;
	constexpr float kNavGoalArrivedAvoid = 45.0f;  // move on after arriving
	constexpr float kNavGoalFailAvoid = 60.0f;     // skip failed targets
	constexpr float kNavGoalNoneRetry = 5.0f;      // nothing to pick
	constexpr int kNavGoalMaxRetries = 2;          // re-issue after interruptions
	constexpr int kNavGoalMaxAttempts = 6;         // including retries after a learned block

	struct EmpiresNavGoalCandidate
	{
		int entity;
		Vector origin;
		float distance;
		const char* className;
	};

	// Enemy on the point or the game reports its capture running (status 3,
	// seen with rising progress in recorder sessions).
	bool empiresPointUnderAttack(const CEmpiresMod::CapturePointObservation& point, const int team)
	{
		if (team == EMP_TEAM_NF)
			return !point.beOccupantUserIds.empty() || (point.beStatusKnown && point.beStatus == 3);
		return !point.nfOccupantUserIds.empty() || (point.nfStatusKnown && point.nfStatus == 3);
	}

	// A spot 400-1200 around the flag that is reachable from it, upper levels
	// included (as_escort NF spawn ground is higher than flag 5). preferHigh asks
	// for at least 64 above the flag first.
	bool pickEmpiresDefendSpot(const Vector& flag, const bool preferHigh, Vector& spot,
		const float kMin = 400.0f, const float kMax = 1200.0f, const Vector* avoidNear = nullptr)
	{
		const auto ground = RCBotNavMesh::CollectLocalGroundSamples(flag, kMax + 400.0f, 0, 0, 100000);
		const float standoff = rcbot_empires_ref_standoff.GetFloat() * 0.8f;
		const float keepClear = standoff > 0.0f && EmpiresNearFreeResourcePoint(flag, kMax + standoff) ? standoff : 0.0f;
		std::vector<Vector> all;
		std::vector<Vector> moved;
		std::vector<Vector> high;
		for (const auto& sample : ground.samples)
		{
			const float d = (sample.origin - flag).Length2D();
			if (d < kMin || d > kMax || (keepClear > 0.0f && EmpiresNearFreeResourcePoint(sample.origin, keepClear)))
				continue;
			all.push_back(sample.origin);
			const bool farEnough = avoidNear == nullptr || (sample.origin - *avoidNear).Length2D() >= 140.0f;
			if (farEnough)
				moved.push_back(sample.origin);
			if (sample.origin.z > flag.z + 64.0f && farEnough)
				high.push_back(sample.origin);
		}
		for (int pass = 0; pass < 3; ++pass)
		{
			const std::vector<Vector>& pool = (pass == 0 && preferHigh) ? high : (pass <= 1 && !moved.empty() ? moved : all);
			for (int attempt = 0; attempt < 6 && !pool.empty(); ++attempt)
			{
				const Vector& candidate = pool[static_cast<std::size_t>(std::rand()) % pool.size()];
				RCBotNavMesh::Path path;
				if (RCBotNavMesh::BuildPath(flag, candidate, path) == RCBotNavMesh::PathResult::SUCCESS)
				{
					spot = candidate;
					return true;
				}
			}
		}
		return false;
	}

	float empiresNavGoalDistance2D(const Vector& a, const Vector& b)
	{
		return (Vector(a.x, a.y, 0.0f) - Vector(b.x, b.y, 0.0f)).Length();
	}
}

void CBotEmpires::endEmpiresNavmeshGoal(const char* event, const char* reason,
	const float avoidSeconds)
{
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const float elapsed = now - m_navGoal.start;
	const bool instantNoPath = reason != nullptr && std::strcmp(reason, "no-path") == 0 && elapsed < 1.0f;
	const unsigned curBlockGen = RCBotNavMesh::BlockGeneration();
	float effectiveAvoid = avoidSeconds;
	if (avoidSeconds > 0.0f && m_navGoal.entity > 0)
	{
		auto slot = std::find_if(m_navGoal.avoid.begin(), m_navGoal.avoid.end(),
			[&](const EmpiresNavGoalAvoid& entry) { return entry.entity == m_navGoal.entity; });
		if (slot == m_navGoal.avoid.end())
			slot = std::find_if(m_navGoal.avoid.begin(), m_navGoal.avoid.end(),
				[&](const EmpiresNavGoalAvoid& entry)
				{
					return !EmpiresGoalRoam::NoPathAvoidStillActive(now, entry.until,
						entry.resetOnBlockGen, entry.blockGen, curBlockGen);
				});
		if (slot == m_navGoal.avoid.end())
		{
			m_navGoal.avoid.push_back(EmpiresNavGoalAvoid{});
			slot = m_navGoal.avoid.end() - 1;
		}
		const bool sameEntitySameGen = slot->entity == m_navGoal.entity &&
			slot->resetOnBlockGen && slot->blockGen == curBlockGen;
		slot->entity = m_navGoal.entity;
		if (instantNoPath)
		{
			slot->noPathStreak = sameEntitySameGen ? (slot->noPathStreak + 1) : 1;
			slot->blockGen = curBlockGen;
			slot->resetOnBlockGen = true;
			effectiveAvoid = (std::max)(avoidSeconds, EmpiresGoalRoam::NoPathBackoffSeconds(slot->noPathStreak));
			if (m_navGoal.type == NAVGOAL_CAPTURE)
				EmpiresTeamDirectorMarkFlagNoPath(getTeam(), m_navGoal.entity, curBlockGen);
		}
		else
		{
			slot->noPathStreak = 0;
			slot->blockGen = curBlockGen;
			slot->resetOnBlockGen = false;
		}
		slot->until = now + effectiveAvoid;
	}
	RCBOT_DIAG("[RCBOT2] goal-roam %s userid=%d type=%s entity=%d class=%s reason=%s dist=%.0f elapsed=%.1f avoid=%.0f bot=(%.0f %.0f %.0f)\n",
		event, engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
		empiresNavGoalTypeName(m_navGoal.type), m_navGoal.entity,
		m_navGoal.cls, reason,
		m_pEdict != nullptr ? empiresNavGoalDistance2D(getOrigin(), m_navGoal.origin) : -1.0f,
		elapsed, effectiveAvoid,
		m_pEdict != nullptr ? getOrigin().x : 0.0f, m_pEdict != nullptr ? getOrigin().y : 0.0f,
		m_pEdict != nullptr ? getOrigin().z : 0.0f);
	if (event != nullptr && std::strcmp(event, "drop") == 0 &&
		EmpiresGoalRoam::IsTransientGoalDropReason(reason) && m_navGoal.entity > 0 && m_navGoal.type >= 0)
	{
		m_navGoal.resumeEntity = m_navGoal.entity;
		m_navGoal.resumeType = m_navGoal.type;
		m_navGoal.resumeUntil = now + EmpiresGoalRoam::kGoalResumeMemorySeconds;
	}
	else if (event != nullptr && (std::strcmp(event, "arrive") == 0 || std::strcmp(event, "fail") == 0 ||
		(reason != nullptr && std::strcmp(reason, "died") == 0)))
	{
		m_navGoal.resumeEntity = -1;
		m_navGoal.resumeType = -1;
		m_navGoal.resumeUntil = 0.0f;
	}
	m_navGoal.active = false;
	m_navGoal.retries = 0;
	m_navGoal.attempts = 0;
}


// ---------------------------------------------------------------------------
// Hostile MG turrets. as_escort: the map's NF turret at (4526 3000) killed BE
// infantry ~1500 away five times in four minutes; the kill shows up as
// suicide with "world" and player_hurt carries no attacker. Ranges from the
// building scripts (scripts_000.vpk "turret range"): MG level 1/2/3 = 2000/3000/4000.
extern IEngineTrace* enginetrace;

namespace
{
	constexpr float kTurretThreatSeconds = 60.0f;   // keep out of its circle this long
	constexpr float kTurretRetreatMargin = 250.0f;  // retreat this far beyond the range
	constexpr float kTurretRetreatTimeout = 20.0f;

	// Up to kMaxTeamTurretThreats (4) known enemy MG turrets per team, shared by all bots
	// (fair intel: reported when shot by the turret or when a Lv2/Lv3 turret is spotted).
	EmpiresThreatMap::TurretThreatEntry s_teamTurretThreats[4][EmpiresThreatMap::kMaxTeamTurretThreats];

	// Shortest 2D distance from p to the segment a-b.
	float empiresSegmentDistance2D(const Vector& a, const Vector& b, const Vector& p)
	{
		const float dx = b.x - a.x, dy = b.y - a.y;
		const float lengthSq = dx * dx + dy * dy;
		float t = lengthSq > 1.0f ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / lengthSq : 0.0f;
		t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
		const float ex = a.x + dx * t - p.x, ey = a.y + dy * t - p.y;
		return std::sqrt(ex * ex + ey * ey);
	}

	int empiresMgTurretLevel(edict_t* pEdict)
	{
		IServerEntity* entity = pEdict != nullptr ? pEdict->GetIServerEntity() : nullptr;
		const char* model = entity != nullptr ? STRING(entity->GetModelName()) : nullptr;
		return EmpiresThreatMap::TurretLevelFromModel(model);
	}

	float empiresMgTurretRange(edict_t* pEdict)
	{
		return EmpiresThreatMap::MgTurretRangeForLevel(empiresMgTurretLevel(pEdict));
	}

	bool empiresTurretHasWorldLos(const Vector& turretOrigin, const Vector& targetEye)
	{
		if (enginetrace == nullptr)
			return true;
		Ray_t ray;
		ray.Init(turretOrigin + Vector(0.0f, 0.0f, 48.0f), targetEye);
		CTraceFilterWorldOnly worldOnly;
		trace_t hit;
		enginetrace->TraceRay(ray, static_cast<int>(EmpiresFireLine::kMaskEmpiresBullet), &worldOnly, &hit);
		return hit.fraction >= 0.95f;
	}

	void syncTeamTurretDangerCircles(int team)
	{
		if (team < 0 || team >= 4)
			return;
		Vector centers[RCBotNavMesh::kMaxTeamDangerCircles];
		float radii[RCBotNavMesh::kMaxTeamDangerCircles] = {};
		int count = 0;
		for (int i = 0; i < EmpiresThreatMap::kMaxTeamTurretThreats && count < RCBotNavMesh::kMaxTeamDangerCircles; ++i)
		{
			const EmpiresThreatMap::TurretThreatEntry& e = s_teamTurretThreats[team][i];
			if (e.entity <= 0 || e.range <= 0.0f)
				continue;
			centers[count] = Vector(e.pos[0], e.pos[1], e.pos[2]);
			radii[count] = e.range;
			++count;
		}
		RCBotNavMesh::SetTeamDangerCircles(team, centers, radii, count);
	}

	// Prunes dead/destroyed turrets and refreshes live level/range (in case an engineer upgraded a
	// known Lv1 turret to Lv2/Lv3). Keeps navmesh danger circles synced.
	template <typename ReadHealthFn>
	void pruneTeamTurretThreats(int team, ReadHealthFn readHealth)
	{
		if (gpGlobals == nullptr || engine == nullptr || team < 0 || team >= 4)
			return;
		bool changed = false;
		for (EmpiresThreatMap::TurretThreatEntry& slot : s_teamTurretThreats[team])
		{
			if (slot.entity <= 0)
				continue;
			edict_t* turret = slot.entity < gpGlobals->maxEntities ? INDEXENT(slot.entity) : nullptr;
			const char* cls = turret != nullptr && !turret->IsFree() ? turret->GetClassName() : nullptr;
			int health = 1;
			const bool alive = cls != nullptr && EmpiresThreatMap::IsEmpiresMgTurretClass(cls) &&
				readHealth(turret, health) && health > 0;
			if (!alive)
			{
				RCBOT_DIAG("[RCBOT2] turret-destroyed team=%d turret=%d lvl=%d\n", team, slot.entity, slot.level);
				slot = EmpiresThreatMap::TurretThreatEntry();
				changed = true;
				continue;
			}
			const int liveLvl = empiresMgTurretLevel(turret);
			const float liveRange = EmpiresThreatMap::MgTurretRangeForLevel(liveLvl);
			if (liveLvl > slot.level || liveRange > slot.range)
			{
				slot.level = liveLvl;
				slot.range = liveRange;
				changed = true;
			}
		}
		if (changed)
			syncTeamTurretDangerCircles(team);
	}

	inline bool noopTurretHealth(const edict_t*, int& health)
	{
		health = 1;
		return true;
	}
}

namespace
{
	class CTraceFilterTurretRocket : public CTraceFilter
	{
	public:
		explicit CTraceFilterTurretRocket(const IHandleEntity* shooter) : m_shooter(shooter) {}
		bool ShouldHitEntity(IHandleEntity* entity, int) override
		{
			const ICollideable* collision = enginetrace->GetCollideable(entity);
			return entity != m_shooter &&
				(collision == nullptr || collision->GetCollisionGroup() != COLLISION_GROUP_VEHICLE_CLIP);
		}

	private:
		const IHandleEntity* m_shooter;
	};

	bool empiresTurretRocketAim(const Vector& eye, edict_t* shooter, edict_t* turret, QAngle& aim,
		const bool allowLargeBuilding = false)
	{
		if (enginetrace == nullptr || turret->GetUnknown() == nullptr)
			return false;
		const Vector origin = CBotGlobals::entityOrigin(turret);
		CBaseEntity* target = turret->GetUnknown()->GetBaseEntity();
		CTraceFilterTurretRocket filter(shooter->GetIServerEntity());
		const float turretHeights[] = {40.0f, 24.0f, 56.0f};
		const float largeHeights[] = {64.0f, 96.0f, 40.0f, 128.0f, 24.0f};
		const float* heights = allowLargeBuilding ? largeHeights : turretHeights;
		const int count = allowLargeBuilding ? 5 : 3;
		for (int i = 0; i < count; ++i)
		{
			const Vector point = origin + Vector(0, 0, heights[i]);
			VectorAngles(point - eye, aim);
			Vector forward, right;
			AngleVectors(aim, &forward, &right, nullptr);
			// CWeaponRPG::PrimaryAttack launches 12 forward and 6 right of the eye.
			const Vector muzzle = eye + forward * 12.0f + right * 6.0f;
			VectorAngles(point - muzzle, aim);
			Ray_t ray;
			// CEmpBaseMissile::Spawn uses a four-unit cube. The game's
			// projectile mask also includes grates and opaque solids.
			ray.Init(muzzle, point, Vector(-2, -2, -2), Vector(2, 2, 2));
			trace_t hit;
			constexpr unsigned int kMissileMask = 0x42c0608b;
			enginetrace->TraceRay(ray, kMissileMask, &filter, &hit);
			// Both RPGs have a 50-unit blast radius. Leave some margin for
			// the collision hull and impact point.
			if (hit.startsolid || !hit.DidHit())
				continue;
			if (hit.m_pEnt == target || hit.endpos.DistToSqr(point) <= 40.0f * 40.0f)
				return true;
			if (allowLargeBuilding && hit.m_pEnt != nullptr && servergameents != nullptr)
			{
				edict_t* hitEdict = servergameents->BaseEntityToEdict(hit.m_pEnt);
				const char* hitClass = hitEdict != nullptr && !hitEdict->IsFree() ? hitEdict->GetClassName() : nullptr;
				if (hitClass != nullptr && std::strncmp(hitClass, "emp_building_", 13) == 0 &&
					std::strstr(hitClass, "physbox") != nullptr &&
					CBotGlobals::entityOrigin(hitEdict).DistToSqr(origin) <= 300.0f * 300.0f)
					return true;
			}
		}
		return false;
	}

	bool findEmpiresBuildingApproachPoint(edict_t* pEdict, const Vector& from, const float extraReach,
		const bool allowFallback, Vector& goalOut)
	{
		const Vector origin = CBotGlobals::entityOrigin(pEdict);
		const ICollideable* collision = pEdict->GetCollideable();
		const Vector base = collision != nullptr ? collision->GetCollisionOrigin() : origin;
		float reach = extraReach;
		if (collision != nullptr)
		{
			const float hx = (std::max)(std::fabs(collision->OBBMins().x), std::fabs(collision->OBBMaxs().x));
			const float hy = (std::max)(std::fabs(collision->OBBMins().y), std::fabs(collision->OBBMaxs().y));
			reach += std::sqrt(hx * hx + hy * hy);
		}
		const float baseYaw = std::atan2(from.y - base.y, from.x - base.x);
		for (int step = 0; step < 8; ++step)
		{
			const float yaw = baseYaw + static_cast<float>((step + 1) / 2) * (step % 2 ? 1.0f : -1.0f) *
				static_cast<float>(M_PI) / 4.0f;
			const Vector wanted = base + Vector(std::cos(yaw), std::sin(yaw), 0.0f) * reach;
			Vector onMesh;
			if (RCBotNavMesh::ClosestPointOnMesh(Vector(wanted.x, wanted.y, base.z + 16.0f), 96.0f, onMesh) &&
				std::fabs(onMesh.z - base.z) < 80.0f)
			{
				goalOut = onMesh;
				return true;
			}
		}
		if (allowFallback)
		{
			Vector onMesh;
			if (RCBotNavMesh::ClosestPointOnMesh(origin, 600.0f, onMesh))
			{
				goalOut = onMesh;
				return true;
			}
		}
		return false;
	}
}

bool CBotEmpires::handleEmpiresTurretRocketFallback(edict_t* turret, const float range,
	const int health, bool logFailure)
{
	const char* weaponName = getTeam() == EMP_TEAM_BE ? "weapon_emp_imp_rpg" : "weapon_emp_nf_rpg";
	const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict);
	if (weapons == nullptr)
		return false;
	edict_t* launcher = nullptr;
	for (int slot = 0; slot < MAX_WEAPONS; ++slot)
	{
		edict_t* weapon = EmpiresCarriedWeapon(weapons[slot]);
		if (weapon != nullptr && std::strcmp(weapon->GetClassName(), weaponName) == 0)
		{
			launcher = weapon;
			break;
		}
	}
	int ammoType = -1, secondary = -1;
	if (launcher != nullptr)
		CClassInterface::getAmmoTypes(launcher, &ammoType, &secondary);
	if (ammoType < 0 || getAmmo(ammoType) <= 0)
	{
		if (logFailure)
			RCBOT_DIAG("[RCBOT2] turret-rpg unavailable userid=%d reason=%s\n",
				engine->GetPlayerUserId(m_pEdict), launcher == nullptr ? "no-launcher" : "no-ammo");
		return false;
	}

	const Vector origin = getOrigin();
	const Vector target = CBotGlobals::entityOrigin(turret);
	const float distance = empiresNavGoalDistance2D(origin, target);
	const int userId = engine->GetPlayerUserId(m_pEdict);
	const int turretIndex = engine->IndexOfEdict(turret);
	const float kRocketMargin = range >= 2500.0f ? 1400.0f : 1200.0f;
	if (distance >= range + 5.0f && distance <= range + kRocketMargin &&
		empiresTurretRocketAim(getEyePosition(), m_pEdict, turret, m_turretAttack.rocketAim))
	{
		releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::MORTAR_OR_GUIDED_RPG, "turret-rpg");
		if (isEmpiresCommanderMoveActive() && engine != nullptr)
		{
			m_commanderMove.failed = true;
			m_commanderMove.stuck = true;
			m_commanderMove.retryAt = engine->Time() + 8.0f;
			m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
		}
		if (m_navGoal.active)
			endEmpiresNavmeshGoal("drop", "turret-rpg", 0.0f);
		haltEmpiresFootLocomotion("turret-rpg");
		m_turretAttack.rocketAim.x = EmpiresActionArbitration::NormalizePitchDeg(m_turretAttack.rocketAim.x);
		m_turretAttack.rocketAim.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(m_turretAttack.rocketAim.y);
		m_turretAttack.rocketAim.z = 0.0f;
		{
			Vector aimFwd;
			AngleVectors(m_turretAttack.rocketAim, &aimFwd);
			setLookVector(getEyePosition() + aimFwd * 256.0f); // LOOK_VECTOR reads this one, unset it is the map origin
			setLookAt(getLookVector());
			setLookAtTask(LOOK_VECTOR);
			m_vViewAngles = m_turretAttack.rocketAim;
		}
		m_turretAttack.rocketTarget = turret;
		m_turretAttack.rocketWeapon = launcher;
		m_turretAttack.rocketAmmoType = ammoType;
		m_turretAttack.rocketAmmo = getAmmo(ammoType);
		m_turretAttack.rocketHealth = health;
		m_turretAttack.rocketFired = false;
		m_turretAttack.rocketApproach = false;
		m_turretAttack.rocketIsThreat = true;
		m_turretAttack.rocketUntil = gpGlobals->curtime + 12.0f;
		selectWeaponName(weaponName);
		RCBOT_DIAG("[RCBOT2] turret-rpg armed userid=%d turret=%d dist=%.0f health=%d\n",
			userId, turretIndex, distance, health);
		return true;
	}

	const auto ground = RCBotNavMesh::CollectLocalGroundSamples(target, range + kRocketMargin + 200.0f, 0, 0, 100000);
	std::vector<Vector> visibleSpots;
	for (const auto& sample : ground.samples)
	{
		const Vector& spot = sample.origin;
		const float distance = empiresNavGoalDistance2D(spot, target);
		QAngle aim;
		if (distance >= range + 40.0f && distance <= range + kRocketMargin &&
			spot.DistToSqr(origin) > 64.0f * 64.0f &&
			spot.DistToSqr(m_turretAttack.lastFireSpot) > 64.0f * 64.0f &&
			empiresTurretRocketAim(spot + Vector(0, 0, 64), m_pEdict, turret, aim))
			visibleSpots.push_back(spot);
	}
	std::sort(visibleSpots.begin(), visibleSpots.end(), [&](const Vector& a, const Vector& b) {
		return a.DistToSqr(origin) < b.DistToSqr(origin);
	});
	for (const Vector& spot : visibleSpots)
	{
		RCBotNavMesh::Path path;
		if (RCBotNavMesh::BuildPath(origin, spot, path, this) != RCBotNavMesh::PathResult::SUCCESS)
			continue;
		if (m_navGoal.active)
			endEmpiresNavmeshGoal("drop", "turret-rpg", 0.0f);
		if (!requestNavigation(spot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			break;
		m_turretAttack.lastFireSpot = spot;
		m_turretAttack.rocketApproach = true;
		m_turretAttack.fireMoveUntil = gpGlobals->curtime + 30.0f;
		RCBOT_DIAG("[RCBOT2] turret-rpg move userid=%d turret=%d to=(%.0f %.0f %.0f) dist=%.0f\n",
			userId, turretIndex, spot.x, spot.y, spot.z, empiresNavGoalDistance2D(spot, target));
		return true;
	}
	if (logFailure)
		RCBOT_DIAG("[RCBOT2] turret-rpg unavailable userid=%d turret=%d reason=no-reachable-spot visible=%zu\n",
			userId, turretIndex, visibleSpots.size());
	return false;
}

void CBotEmpires::tickEmpiresTurretRocket()
{
	edict_t* target = m_turretAttack.rocketTarget.get();
	edict_t* weapon = m_turretAttack.rocketWeapon.get();
	const float now = gpGlobals->curtime;
	const bool threatMode = m_turretAttack.rocketIsThreat;
	const char* targetClass = target != nullptr && !target->IsFree() && target->GetClassName() != nullptr ?
		target->GetClassName() : "";
	const bool isVehicle = IsEmpiresVehicleClassName(targetClass);
	int health = 0;
	float vehicleTotal = 0.0f;
	// Vehicles: hull plus armor sides (m_iHealth alone reads 0 here and misses armor hits).
	const bool hasHealth = target != nullptr && !target->IsFree() &&
		(isVehicle ? EmpiresVehicleDamageTotal(target, vehicleTotal) :
			readEmpiresEntityIntProperty(target, "m_iHealth", health));
	if (isVehicle)
		health = static_cast<int>(vehicleTotal);
	const bool targetAlive = isVehicle ? EmpiresVehicleAlive(this, target) : (hasHealth && health > 0);
	const bool hit = m_turretAttack.rocketFired && hasHealth && m_turretAttack.rocketHealth > 0 &&
		health < m_turretAttack.rocketHealth;
	// Against a vehicle only a close enemy on foot (< 400 HU) breaks the shot off:
	// the vehicle's own seated crew or distant infantry must not interrupt anti-armor fire.
	const bool vehicleFocus = isVehicle && rcbot_empires_grenadier_rpg_vehicle_priority.GetBool();
	const bool enemyOnFoot = m_pEnemy.get() != nullptr && EmpiresVehiclePlayerVehicle(this, m_pEnemy.get()) < 0;
	const bool enemyInterrupt = !threatMode && hasSomeConditions(CONDITION_SEE_CUR_ENEMY) &&
		m_pEnemy.get() != nullptr &&
		(!vehicleFocus || (enemyOnFoot &&
			(CBotGlobals::entityOrigin(m_pEnemy.get()) - getOrigin()).Length2D() <
				EmpiresTankSpot::kCloseThreatSelfDefenseDist));
	const bool threatStillTracked = threatMode && target != nullptr && !target->IsFree() &&
		(m_turretThreat.hitBy.get() == target || EmpiresIsTeamTurretThreat(getTeam(), engine->IndexOfEdict(target)));
	if (hit || !targetAlive || weapon == nullptr || enemyInterrupt ||
		(threatMode && !threatStillTracked) ||
		now >= m_turretAttack.rocketUntil)
	{
		RCBOT_DIAG("[RCBOT2] %s result=%s userid=%d target=%d class=%s health_before=%d health=%d fired=%d\n",
			threatMode ? "turret-rpg" : "building-rpg",
			hit ? "hit" : (enemyInterrupt ? "enemy-interrupt" : (m_turretAttack.rocketFired ? "fired-done" : "fail")),
			engine->GetPlayerUserId(m_pEdict), target != nullptr ? engine->IndexOfEdict(target) : -1,
			targetClass, m_turretAttack.rocketHealth, health, m_turretAttack.rocketFired);
		m_turretAttack.rocketUntil = 0.0f;
		if ((hit || !targetAlive || enemyInterrupt) &&
			(m_rpg.guideTarget.get() == target || enemyInterrupt))
		{
			m_rpg.guideUntil = 0.0f;
			m_rpg.guideTarget = nullptr;
		}
		if (threatMode)
			m_turretAttack.mortarNext = now + (hit ? 0.5f : 10.0f);
		else
			m_buildingAttack.next = now + (hit || m_turretAttack.rocketFired ? 0.5f : 4.0f);
		m_pButtons->letGo(IN_ATTACK);
		m_pButtons->letGo(IN_RELOAD);
		m_iButtons &= ~(IN_ATTACK | IN_RELOAD);
		return;
	}
	edict_t* active = CClassInterface::getCurrentWeapon(m_pEdict);
	const char* expected = getTeam() == EMP_TEAM_BE ? "weapon_emp_imp_rpg" : "weapon_emp_nf_rpg";
	// Continuously refresh and sync precision rocket aim onto m_vViewAngles + LOOK_VECTOR
	// so moving targets stay tracked during deploy/reload/flight and outgoing commands already
	// carry the exact ballistic angles before alterOutgoingUserCmd() (0 view-overridden clobbers).
	if (target != nullptr && !target->IsFree())
	{
		QAngle liveAim;
		if (empiresTurretRocketAim(getEyePosition(), m_pEdict, target, liveAim, !threatMode))
			m_turretAttack.rocketAim = liveAim;
		m_turretAttack.rocketAim.x = EmpiresActionArbitration::NormalizePitchDeg(m_turretAttack.rocketAim.x);
		m_turretAttack.rocketAim.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(m_turretAttack.rocketAim.y);
		m_turretAttack.rocketAim.z = 0.0f;
		Vector aimFwd;
		AngleVectors(m_turretAttack.rocketAim, &aimFwd);
		setLookVector(getEyePosition() + aimFwd * 256.0f); // LOOK_VECTOR reads this one, unset it is the map origin
		setLookAt(getLookVector());
		setLookAtTask(LOOK_VECTOR);
		m_vViewAngles = m_turretAttack.rocketAim;
	}
	if (active == nullptr || active->IsFree() || active->GetClassName() == nullptr ||
		std::strcmp(active->GetClassName(), expected) != 0)
	{
		selectWeaponName(expected);
		return;
	}
	weapon = active;
	m_turretAttack.rocketWeapon = weapon;

	if (!m_turretAttack.rocketFired &&
		getAmmo(m_turretAttack.rocketAmmoType) < m_turretAttack.rocketAmmo)
	{
		m_turretAttack.rocketFired = true;
		// TODO 65: Hand fired building/turret/vehicle RPG shots directly into active beam-rider
		// guidance (keeping IN_ATTACK held until impact) instead of releasing primary fire early.
		const float guideDist = target != nullptr && !target->IsFree() ?
			(CBotGlobals::entityOrigin(target) - getOrigin()).Length() : 1500.0f;
		const float guideDur = EmpiresSkirmishLogic::ComputeRpgGuideDurationSec(guideDist, vehicleFocus);
		if (rcbot_empires_rpg_guide.GetBool() && target != nullptr && !target->IsFree())
		{
			m_rpg.guideTarget = target;
			m_rpg.guideUntil = (std::max)(m_rpg.guideUntil, now + guideDur);
		}
		else
		{
			m_pButtons->letGo(IN_ATTACK);
		}
		if (!threatMode)
			m_turretAttack.rocketUntil = (std::min)(m_turretAttack.rocketUntil, now + guideDur);
		RCBOT_DIAG("[RCBOT2] %s fired userid=%d target=%d class=%s ammo=%d guide=%.1f\n",
			threatMode ? "turret-rpg" : "building-rpg",
			engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(target), targetClass,
			getAmmo(m_turretAttack.rocketAmmoType), guideDur);
	}
	if (m_turretAttack.rocketFired)
		return;

	bool loaded = false;
	if (!readEmpiresBoolProperty(m_pEdict, "m_bRPGLoaded", loaded))
		return;
	if (!loaded)
	{
		m_pButtons->tap(IN_RELOAD);
		return;
	}
	float nextPrimary = 0.0f, nextAttack = 0.0f;
	const bool rangeOk = threatMode ?
		(empiresNavGoalDistance2D(getOrigin(), CBotGlobals::entityOrigin(target)) >=
			empiresMgTurretRange(target) + 5.0f) :
		(empiresNavGoalDistance2D(getOrigin(), CBotGlobals::entityOrigin(target)) >= 200.0f);
	if (readEmpiresWeaponFloatProperty(weapon, "m_flNextPrimaryAttack", nextPrimary) &&
		readEmpiresDebugFloatProperty(m_pEdict, "m_flNextAttack", nextAttack) &&
		now >= nextPrimary && now >= nextAttack && rangeOk &&
		empiresTurretRocketAim(getEyePosition(), m_pEdict, target, m_turretAttack.rocketAim, !threatMode))
	{
		m_turretAttack.rocketAim.x = EmpiresActionArbitration::NormalizePitchDeg(m_turretAttack.rocketAim.x);
		m_turretAttack.rocketAim.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(m_turretAttack.rocketAim.y);
		m_turretAttack.rocketAim.z = 0.0f;
		Vector aimFwd;
		AngleVectors(m_turretAttack.rocketAim, &aimFwd);
		setLookVector(getEyePosition() + aimFwd * 256.0f); // LOOK_VECTOR reads this one, unset it is the map origin
		setLookAt(getLookVector());
		setLookAtTask(LOOK_VECTOR);
		m_vViewAngles = m_turretAttack.rocketAim;
		m_pButtons->letGo(IN_RELOAD);
		m_pButtons->tap(IN_ATTACK);
	}
}

void CBotEmpires::noteEmpiresTurretThreat(edict_t* pAttacker, const Vector* damageOrigin)
{
	if (gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr)
		return;
	// A player attacker within turret range shot us himself.
	if (pAttacker != nullptr && pAttacker != m_pEdict && CBotGlobals::isPlayer(pAttacker) &&
		(CBotGlobals::entityOrigin(pAttacker) - getOrigin()).Length() < 1500.0f)
		return;
	const int team = getTeam();
	const Vector eye = getEyePosition();
	float best = 0.0f;
	edict_t* turret = nullptr;
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* pEdict = INDEXENT(index);
		if (pEdict == nullptr || pEdict->IsFree())
			continue;
		const char* className = pEdict->GetClassName();
		if (!EmpiresThreatMap::IsEmpiresMgTurretClass(className))
			continue;
		int turretTeam = -1, health = 0;
		// Map-placed turrets report no team (registry: team=-1); the class name tells it.
		if (!readEmpiresEntityIntProperty(pEdict, "m_iTeamNum", turretTeam) ||
			(turretTeam != EMP_TEAM_NF && turretTeam != EMP_TEAM_BE))
			turretTeam = std::strncmp(className, "emp_building_nf_", 16) == 0 ? EMP_TEAM_NF :
				(std::strncmp(className, "emp_building_imp_", 17) == 0 ? EMP_TEAM_BE : -1);
		if (turretTeam == team || turretTeam < 0 ||
			!readEmpiresEntityIntProperty(pEdict, "m_iHealth", health) || health <= 0)
			continue;
		const Vector origin = CBotGlobals::entityOrigin(pEdict);
		// CBasePlayer stores the inflictor's origin for the actual damage.
		// Keep this per bot and per turret, separately from inferred threats.
		if (pEdict == pAttacker ||
			(damageOrigin != nullptr && damageOrigin->DistToSqr(origin) < 1.0f))
		{
			if (m_turretThreat.hitBy.get() != pEdict)
			{
				RCBOT_DIAG("[RCBOT2] turret-hit confirmed userid=%d turret=%d\n",
					engine->GetPlayerUserId(m_pEdict), index);
				m_turretThreat.hitBy = pEdict;
			}
			turret = pEdict;
			best = (origin - eye).Length();
			break;
		}
		if (damageOrigin != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY))
			continue;
		const float range = empiresMgTurretRange(pEdict);
		const float distance = (origin - eye).Length();
		if (distance > range + 100.0f || (turret != nullptr && distance >= best))
			continue;
		if (enginetrace != nullptr)
		{
			Ray_t ray;
			ray.Init(origin + Vector(0, 0, 48), eye);
			CTraceFilterWorldOnly worldOnly;
			trace_t hit;
			enginetrace->TraceRay(ray, static_cast<int>(EmpiresFireLine::kMaskEmpiresBullet), &worldOnly, &hit);
			if (hit.fraction < 0.97f)
				continue;
		}
		turret = pEdict;
		best = distance;
	}
	if (turret == nullptr)
	{
		if (pAttacker != nullptr && pAttacker->GetClassName() != nullptr &&
			EmpiresThreatMap::IsEmpiresMgTurretClass(pAttacker->GetClassName()))
			RCBOT_DIAG("[RCBOT2] turret-threat none userid=%d bot=(%.0f %.0f %.0f)\n", engine->GetPlayerUserId(m_pEdict),
				getOrigin().x, getOrigin().y, getOrigin().z);
		return;
	}
	const float now = gpGlobals->curtime;
	const int index = engine->IndexOfEdict(turret);
	const int level = empiresMgTurretLevel(turret);
	const float range = EmpiresThreatMap::MgTurretRangeForLevel(level);
	const bool known = index == m_turretThreat.entity && m_turretThreat.until > now && m_turretThreat.level >= level;
	m_turretThreat.entity = index;
	m_turretThreat.origin = CBotGlobals::entityOrigin(turret);
	m_turretThreat.range = range;
	m_turretThreat.level = level;
	m_turretThreat.until = now + kTurretThreatSeconds;
	const int myTeam = getTeam();
	if (myTeam >= 0 && myTeam < 4)
	{
		pruneTeamTurretThreats(myTeam, [this](const edict_t* e, int& hp) {
			return readEmpiresEntityIntProperty(e, "m_iHealth", hp);
		});
		EmpiresThreatMap::UpsertTurretThreat(s_teamTurretThreats[myTeam],
			EmpiresThreatMap::kMaxTeamTurretThreats, index,
			m_turretThreat.origin.x, m_turretThreat.origin.y, m_turretThreat.origin.z,
			range, level, m_turretThreat.until, m_turretThreat.hitBy.get() == turret);
		syncTeamTurretDangerCircles(myTeam);
		// Fair intel: a turret that shot us is now known to the team's threat map and tanks.
		EmpiresTeamIntelReportSight(this, turret);
	}
	if (!m_turretThreat.retreating)
		m_turretThreat.retreatPending = true;
	if (!known)
		RCBOT_DIAG("[RCBOT2] turret-threat userid=%d turret=%d class=%s lvl=%d pos=(%.0f %.0f %.0f) range=%.0f dist=%.0f bot=(%.0f %.0f %.0f)\n",
			engine->GetPlayerUserId(m_pEdict), index, turret->GetClassName(), level,
			m_turretThreat.origin.x, m_turretThreat.origin.y, m_turretThreat.origin.z,
			m_turretThreat.range, best, getOrigin().x, getOrigin().y, getOrigin().z);
}

void EmpiresNoteFairIntelMgTurret(int team, int entityIndex, const Vector& origin, int level, float range, float now)
{
	if (team < 0 || team >= 4 || entityIndex <= 0)
		return;
	pruneTeamTurretThreats(team, noopTurretHealth);
	const int slot = EmpiresThreatMap::UpsertTurretThreat(s_teamTurretThreats[team],
		EmpiresThreatMap::kMaxTeamTurretThreats, entityIndex,
		origin.x, origin.y, origin.z, range, level, now + kTurretThreatSeconds, false);
	if (slot >= 0)
		syncTeamTurretDangerCircles(team);
}

int EmpiresGetTeamTurretThreats(int team, EmpiresThreatMap::TurretThreatEntry* outEntries, int maxEntries)
{
	if (team < 0 || team >= 4 || outEntries == nullptr || maxEntries <= 0)
		return 0;
	pruneTeamTurretThreats(team, noopTurretHealth);
	int n = 0;
	for (int i = 0; i < EmpiresThreatMap::kMaxTeamTurretThreats && n < maxEntries; ++i)
	{
		if (s_teamTurretThreats[team][i].entity > 0)
			outEntries[n++] = s_teamTurretThreats[team][i];
	}
	return n;
}

bool EmpiresIsTeamTurretThreat(int team, int entityIndex)
{
	if (team < 0 || team >= 4 || entityIndex <= 0)
		return false;
	pruneTeamTurretThreats(team, noopTurretHealth);
	for (int i = 0; i < EmpiresThreatMap::kMaxTeamTurretThreats; ++i)
		if (s_teamTurretThreats[team][i].entity == entityIndex)
			return true;
	return false;
}

bool CBotEmpires::isInsideEmpiresTurretThreat(const Vector& point)
{
	return isEmpiresTurretThreatOnLine(point, point);
}

// Any known enemy MG turret covers some part of the straight line a-b.
bool CBotEmpires::isEmpiresTurretThreatOnLine(const Vector& a, const Vector& b)
{
	const int team = getTeam();
	if (gpGlobals == nullptr || team < 0 || team >= 4)
		return false;
	pruneTeamTurretThreats(team, [this](const edict_t* e, int& hp) {
		return readEmpiresEntityIntProperty(e, "m_iHealth", hp);
	});
	for (const EmpiresThreatMap::TurretThreatEntry& threat : s_teamTurretThreats[team])
	{
		if (threat.entity <= 0 || threat.range <= 0.0f)
			continue;
		const Vector tPos(threat.pos[0], threat.pos[1], threat.pos[2]);
		if (empiresSegmentDistance2D(a, b, tPos) < threat.range)
			return true;
	}
	return false;
}

bool CBotEmpires::handleEmpiresTurretThreat()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pSchedules == nullptr || m_pEdict == nullptr || !isAlive())
		return false;
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	const int userId = engine->GetPlayerUserId(m_pEdict);
	const bool inVeh = EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0;
	const EmpiresActionArbitration::EvaluationResult ownerEval = evaluateEmpiresActionOwner();
	const bool ownOrSyntheticOrder = m_commanderMove.synthetic ||
		EmpiresCommanderOrderIsOurs(team, engine->IndexOfEdict(m_pEdict));
	const bool blockedByOwner = m_hurtCover.coverScheduleActive || inVeh || hasActiveHumanCommanderOrder() ||
		(ownerEval.owner != EmpiresActionOwner::NONE &&
		 ownerEval.owner != EmpiresActionOwner::COVER &&
		 ownerEval.owner != EmpiresActionOwner::SKIRMISH_COMBAT &&
		 ownerEval.owner != EmpiresActionOwner::SQUAD_SPATIAL_MOVE &&
		 !(ownerEval.owner == EmpiresActionOwner::COMMANDER_MOVE && ownOrSyntheticOrder));
	if (blockedByOwner)
	{
		if (m_turretThreat.retreating)
		{
			m_turretThreat.retreating = false;
			m_turretThreat.retreatIsLosCover = false;
		}
		return false;
	}

	if (m_turretThreat.retreating)
	{
		const float dist = empiresNavGoalDistance2D(getOrigin(), m_turretThreat.retreatPoint);
		const float turretDist = empiresNavGoalDistance2D(getOrigin(), m_turretThreat.origin);
		const bool hasLosNow = m_turretThreat.retreatIsLosCover &&
			empiresTurretHasWorldLos(m_turretThreat.origin, getEyePosition());
		const char* endReason = EmpiresThreatMap::TurretRetreatEndReason(
			dist, turretDist, m_turretThreat.range, m_turretThreat.retreatIsLosCover,
			hasLosNow, m_pSchedules->isEmpty(), now, m_turretThreat.retreatDeadline);
		if (endReason != nullptr)
		{
			m_turretThreat.retreating = false;
			const bool wasCover = m_turretThreat.retreatIsLosCover;
			m_turretThreat.retreatIsLosCover = false;
			m_turretThreat.proactiveCooldownUntil = now + (wasCover ? 4.0f : 2.5f);
			if (!m_pSchedules->isEmpty() || m_navigationIntent.active)
			{
				cancelNavigationAttempt("turret-retreat-end");
				m_pSchedules->freeMemory();
			}
			if (m_commanderMove.failed && m_commanderMove.stuck && ownOrSyntheticOrder)
				m_commanderMove.retryAt = (std::min)(m_commanderMove.retryAt, static_cast<float>(engine->Time()) + 1.0f);
			RCBOT_DIAG("[RCBOT2] turret-retreat end userid=%d reason=%s mode=%s lvl=%d dist=%.0f turret_dist=%.0f\n",
				userId, endReason, wasCover ? "los-cover" : "exit-range", m_turretThreat.level, dist, turretDist);
			return false;
		}
		requestEmpiresForwardSprint(0.6f);
		// The route drained early: ask again, at most once a second; after three drained routes the point has
		// no path: skip it for 30 s and pick another one (stall-escalate).
		if (m_pSchedules->isEmpty() && now >= m_turretThreat.retreatNextAsk)
		{
			m_turretThreat.retreatNextAsk = now + 1.0f;
			if (++m_turretThreat.retreatReasks > 3)
			{
				// Stage 1: another point next frame; stage 2 (a second dead point within 30 s): fight on.
				const bool again = now >= m_turretThreat.retreatFailedUntil;
				RCBOT_DIAG("[RCBOT2] stall-escalate who=turret-retreat stage=%d reason=no-path userid=%d to=(%.0f %.0f %.0f)\n",
					again ? 1 : 2, userId, m_turretThreat.retreatPoint.x, m_turretThreat.retreatPoint.y,
					m_turretThreat.retreatPoint.z);
				m_turretThreat.retreatFailed = m_turretThreat.retreatPoint;
				m_turretThreat.retreatFailedUntil = now + 30.0f;
				m_turretThreat.retreating = false;
				m_turretThreat.retreatIsLosCover = false;
				m_turretThreat.retreatPending = again;
				return false;
			}
			requestNavigation(m_turretThreat.retreatPoint, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0);
		}
		return true;
	}

	// TODO 74: Proactive LOS cover against team-known Lv2/Lv3 MG turrets (fair intel) before
	// walking across open ground and eating 37.5-75 DPS.
	if (!m_turretThreat.retreatPending && team >= 0 && team < 4 &&
		now >= m_turretThreat.proactiveCheckAt && now >= m_turretThreat.proactiveCooldownUntil)
	{
		m_turretThreat.proactiveCheckAt = now + 0.4f;
		pruneTeamTurretThreats(team, [this](const edict_t* e, int& hp) {
			return readEmpiresEntityIntProperty(e, "m_iHealth", hp);
		});
		const Vector myPos = getOrigin();
		const Vector myEye = getEyePosition();
		int bestSlot = -1;
		float bestRatio = 2.0f;
		for (int i = 0; i < EmpiresThreatMap::kMaxTeamTurretThreats; ++i)
		{
			const EmpiresThreatMap::TurretThreatEntry& e = s_teamTurretThreats[team][i];
			if (e.entity <= 0 || e.level < 2 || e.range <= 0.0f)
				continue;
			const Vector tPos(e.pos[0], e.pos[1], e.pos[2]);
			const float d2 = empiresNavGoalDistance2D(myPos, tPos);
			if (d2 > e.range + 100.0f)
				continue;
			const bool los = empiresTurretHasWorldLos(tPos, myEye);
			if (!EmpiresThreatMap::ShouldTriggerProactiveTurretCover(e.level, e.range, d2, los, false, false))
				continue;
			const float ratio = d2 / e.range;
			if (ratio < bestRatio)
			{
				bestRatio = ratio;
				bestSlot = i;
			}
		}
		if (bestSlot >= 0)
		{
			const EmpiresThreatMap::TurretThreatEntry& e = s_teamTurretThreats[team][bestSlot];
			m_turretThreat.entity = e.entity;
			m_turretThreat.origin = Vector(e.pos[0], e.pos[1], e.pos[2]);
			m_turretThreat.range = e.range;
			m_turretThreat.level = e.level;
			m_turretThreat.until = (std::max)(m_turretThreat.until, now + kTurretThreatSeconds);
			m_turretThreat.retreatPending = true;
		}
	}

	if (!m_turretThreat.retreatPending)
		return false;
	m_turretThreat.retreatPending = false;
	const float distToTurret = empiresNavGoalDistance2D(getOrigin(), m_turretThreat.origin);
	if (m_turretThreat.range <= 0.0f || distToTurret > m_turretThreat.range + 100.0f)
		return false;

	Vector away = getOrigin() - m_turretThreat.origin;
	away.z = 0.0f;
	if (away.Length2D() < 1.0f)
		away = Vector(1, 0, 0);
	away.NormalizeInPlace();
	const float baseYaw = std::atan2(away.y, away.x);

	bool found = false;
	bool useLosCover = false;
	Vector best;
	float bestDistance = 0.0f;

	// TODO 74: When deep inside a Lv2/Lv3 MG turret's 3000-4000 HU killzone, first search for
	// immediate local LOS cover (180..620 HU behind terrain/wall/building) ranked with the threat map.
	if (EmpiresThreatMap::ShouldPreferLosCoverOverExit(distToTurret, m_turretThreat.range, m_turretThreat.level))
	{
		float bestCoverCost = 1.0e9f;
		static constexpr float kCoverRadii[] = { 180.0f, 300.0f, 450.0f, 620.0f };
		static constexpr float kCoverAngles[] = { 0.0f, 45.0f, -45.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f };
		const Vector myPos = getOrigin();
		for (const float r : kCoverRadii)
		{
			for (const float deg : kCoverAngles)
			{
				const float yaw = baseYaw + deg * static_cast<float>(M_PI) / 180.0f;
				const Vector probe = myPos + Vector(std::cos(yaw), std::sin(yaw), 0.0f) * r;
				Vector onMesh;
				if (!RCBotNavMesh::ClosestPointOnMesh(Vector(probe.x, probe.y, myPos.z), 160.0f, onMesh) ||
					std::fabs(onMesh.z - myPos.z) > 220.0f ||
					(onMesh - myPos).Length2D() < 90.0f ||
					(now < m_turretThreat.retreatFailedUntil &&
						empiresNavGoalDistance2D(onMesh, m_turretThreat.retreatFailed) < 250.0f))
					continue;
				if (empiresTurretHasWorldLos(m_turretThreat.origin, onMesh + Vector(0.0f, 0.0f, 64.0f)))
					continue;
				RCBotNavMesh::Path path;
				if (RCBotNavMesh::BuildPath(myPos, onMesh, path, this) != RCBotNavMesh::PathResult::SUCCESS ||
					path.length > 1050.0f)
					continue;
				const float mapThreat = EmpiresThreatAt(team, onMesh);
				const float cost = path.length + EmpiresThreatMap::CoverThreatCost(mapThreat);
				if (cost < bestCoverCost)
				{
					bestCoverCost = cost;
					best = onMesh;
					bestDistance = path.length;
					found = true;
					useLosCover = true;
				}
			}
			if (found)
				break;
		}
	}

	// Fallback (or already near the outer rim): straight away from the turret, or up to 60 degrees off it;
	// nearest mesh point that lies outside the range.
	if (!found)
	{
		for (const float offset : { 0.0f, 30.0f, -30.0f, 60.0f, -60.0f })
		{
			const float yaw = baseYaw + offset * static_cast<float>(M_PI) / 180.0f;
			const Vector wanted = m_turretThreat.origin +
				Vector(std::cos(yaw), std::sin(yaw), 0.0f) * (m_turretThreat.range + kTurretRetreatMargin);
			Vector onMesh;
			if (!RCBotNavMesh::ClosestPointOnMesh(Vector(wanted.x, wanted.y, getOrigin().z), 600.0f, onMesh) ||
				empiresNavGoalDistance2D(onMesh, m_turretThreat.origin) < m_turretThreat.range + 50.0f ||
				std::fabs(onMesh.z - getOrigin().z) > 400.0f ||
				(now < m_turretThreat.retreatFailedUntil && empiresNavGoalDistance2D(onMesh, m_turretThreat.retreatFailed) < 400.0f))
				continue;
			const float distance = (onMesh - getOrigin()).Length();
			if (!found || distance < bestDistance)
			{
				found = true;
				best = onMesh;
				bestDistance = distance;
			}
		}
	}
	if (!found)
	{
		m_turretThreat.proactiveCooldownUntil = now + 4.0f;
		RCBOT_DIAG("[RCBOT2] turret-retreat none userid=%d turret=%d lvl=%d\n",
			userId, m_turretThreat.entity, m_turretThreat.level);
		return false;
	}
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::COVER, "turret-retreat");
	if (isEmpiresCommanderMoveActive() && ownOrSyntheticOrder)
	{
		m_commanderMove.temporarilyPaused = true;
		cancelNavigationAttempt("turret-retreat");
		m_commanderMove.temporarilyPaused = false;
		m_commanderMove.failed = true;
		m_commanderMove.stuck = true;
		m_commanderMove.retries = (std::max)(0, m_commanderMove.retries - 1);
		m_commanderMove.retryAt = static_cast<float>(engine->Time()) + (useLosCover ? 6.0f : 12.0f);
	}
	else
	{
		cancelNavigationAttempt("turret-retreat");
	}
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "turret-threat", 0.0f);
	m_pSchedules->freeMemory();
	if (!requestNavigation(best, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
	{
		m_turretThreat.proactiveCooldownUntil = now + 3.0f;
		RCBOT_DIAG("[RCBOT2] turret-retreat rejected userid=%d\n", userId);
		return false;
	}
	m_turretThreat.retreating = true;
	m_turretThreat.retreatIsLosCover = useLosCover;
	m_turretThreat.retreatPoint = best;
	m_turretThreat.retreatDeadline = now + (useLosCover ? 8.0f : kTurretRetreatTimeout);
	m_turretThreat.retreatReasks = 0;
	m_turretThreat.retreatNextAsk = now + 1.0f;
	requestEmpiresForwardSprint(useLosCover ? 4.0f : 5.0f);
	RCBOT_DIAG("[RCBOT2] turret-retreat start userid=%d turret=%d lvl=%d mode=%s to=(%.0f %.0f %.0f) dist=%.0f turret_dist=%.0f\n",
		userId, m_turretThreat.entity, m_turretThreat.level, useLosCover ? "los-cover" : "exit-range",
		best.x, best.y, best.z, bestDistance, distToTurret);
	return true;
}

// Grenadier against a team-known MG turret (TODO 74):
// - Lv3 (4000 HU, flat mortar reach ~4050 HU): beam-guided RPG from outside range FIRST, mortar uphill fallback.
// - Lv2 (3000 HU): mortar from outside range OR RPG fallback (no personal hitBy requirement).
// - Lv1 (2000 HU): mortar from outside range, RPG fallback after mortar failures / direct hit.
bool CBotEmpires::handleEmpiresGrenadierTurretAttack()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pSchedules == nullptr)
		return false;
	const int team = getTeam();
	if (team < 0 || team >= 4)
		return false;
	pruneTeamTurretThreats(team, [this](const edict_t* e, int& hp) {
		return readEmpiresEntityIntProperty(e, "m_iHealth", hp);
	});
	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classProperty = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classProperty) ||
		classId != EMP_CLASS_GRENADIER)
		return false;

	const Vector origin = getOrigin();
	const EmpiresThreatMap::TurretThreatEntry* bestThreat = nullptr;
	float bestThreatScore = 1.0e9f;
	for (const EmpiresThreatMap::TurretThreatEntry& cand : s_teamTurretThreats[team])
	{
		if (cand.entity <= 0 || cand.range <= 0.0f)
			continue;
		const Vector tPos(cand.pos[0], cand.pos[1], cand.pos[2]);
		const float d = empiresNavGoalDistance2D(origin, tPos);
		const float maxDist = cand.level >= 2 ? EmpiresThreatMap::kGrenadierTurretMaxDistLv23 :
			EmpiresThreatMap::kGrenadierTurretMaxDistLv1;
		if (d > maxDist)
			continue;
		const float score = d - (cand.level >= 3 ? 1600.0f : (cand.level == 2 ? 800.0f : 0.0f));
		if (score < bestThreatScore)
		{
			bestThreatScore = score;
			bestThreat = &cand;
		}
	}
	if (bestThreat == nullptr)
		return false;

	const EmpiresThreatMap::TurretThreatEntry& threat = *bestThreat;
	const Vector threatOrigin(threat.pos[0], threat.pos[1], threat.pos[2]);
	edict_t* turret = INDEXENT(threat.entity);
	if (turret == nullptr || turret->IsFree())
		return false;
	if (m_turretThreat.fireTarget.get() != turret)
	{
		m_turretThreat.fireTarget = turret;
		m_turretAttack.mortarFails = 0;
		m_turretAttack.mortarShots = 0;
		m_turretAttack.mortarWasActive = false;
		m_turretAttack.outOfReachLogged = false;
		m_turretAttack.rocketApproach = false;
		m_turretAttack.lastFireSpot = vec3_origin;
		m_turretAttack.failedMortarSpot = vec3_origin;
		m_turretAttack.mortarNext = 0.0f;
		m_turretAttack.fireMoveNext = 0.0f;
		m_turretAttack.fireMoveUntil = 0.0f;
	}
	const bool confirmedHitBySelf = m_turretThreat.hitBy.get() == turret;
	const float now = gpGlobals->curtime;
	const int userId = engine->GetPlayerUserId(m_pEdict);
	int health = 0;
	readEmpiresEntityIntProperty(turret, "m_iHealth", health);

	// Check RPG ammo availability for DecideGrenadierTurretWeapon.
	bool hasRpgAmmo = false;
	if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
	{
		const char* rpgName = team == EMP_TEAM_BE ? "weapon_emp_imp_rpg" : "weapon_emp_nf_rpg";
		for (int slot = 0; slot < MAX_WEAPONS; ++slot)
		{
			edict_t* w = EmpiresCarriedWeapon(weapons[slot]);
			if (w != nullptr && w->GetClassName() != nullptr && std::strcmp(w->GetClassName(), rpgName) == 0)
			{
				int pri = -1, sec = -1;
				CClassInterface::getAmmoTypes(w, &pri, &sec);
				hasRpgAmmo = pri >= 0 && getAmmo(pri) > 0;
				break;
			}
		}
	}

	// Farthest 2D distance a shell from height 'fromZ' reaches the turret base:
	// d^2 = v^4/g^2 - 2 h v^2/g (low and high arc meet at 45 degrees).
	const float target_z = threatOrigin.z + 16.0f;
	auto maxReach = [&](const float fromZ) {
		const double v2 = 1800.0 * 1800.0, g = 800.0;
		const double h = target_z - (fromZ + 48.0);
		const double d2 = v2 * v2 / (g * g) - 2.0 * h * v2 / g;
		return d2 > 0.0 ? static_cast<float>(std::sqrt(d2)) : 0.0f;
	};
	const float distance = empiresNavGoalDistance2D(origin, threatOrigin);
	const bool mortarUsable = !empiresMortarUnusable() &&
		!(gpGlobals != nullptr && gpGlobals->curtime - gpGlobals->realtime > 25.0f);
	const EmpiresThreatMap::GrenadierTurretWeapon weaponChoice =
		EmpiresThreatMap::DecideGrenadierTurretWeapon(
			threat.level, threat.range, distance, mortarUsable, hasRpgAmmo,
			maxReach(origin.z), m_turretAttack.mortarFails, confirmedHitBySelf);
	const bool canUseRocket = hasRpgAmmo && (threat.level >= 2 || confirmedHitBySelf || m_turretAttack.mortarFails >= 2);

	// A shot is under way: let the mortar action finish.
	if (isEmpiresMortarActionActive())
	{
		m_turretAttack.mortarWasActive = true;
		return true;
	}
	if (m_turretAttack.mortarWasActive)
	{
		m_turretAttack.mortarWasActive = false;
		const bool ok = m_mortar.state == EmpiresMortarActionState::COMPLETE;
		m_turretAttack.mortarFails = ok ? 0 : m_turretAttack.mortarFails + 1;
		if (ok)
			++m_turretAttack.mortarShots;
		else
			m_turretAttack.failedMortarSpot = m_turretAttack.settleOrigin;
		m_turretAttack.mortarNext = now + (ok ? 0.5f : 0.0f);
		m_turretAttack.fireMoveUntil = 0.0f;
		RCBOT_DIAG("[RCBOT2] turret-mortar shot userid=%d turret=%d lvl=%d result=%s health=%d fails=%d shots=%d\n",
			userId, threat.entity, threat.level, ok ? "fired" : "fail", health, m_turretAttack.mortarFails,
			m_turretAttack.mortarShots);
		if (canUseRocket && m_turretAttack.mortarFails >= 2 &&
			handleEmpiresTurretRocketFallback(turret, threat.range, health, false))
			return true;
		if (m_turretAttack.mortarFails >= 3)
		{
			m_turretAttack.mortarFails = 0;
			m_turretAttack.mortarNext = now + 30.0f;
			return false;
		}
	}
	if (now < m_turretAttack.mortarNext && m_turretAttack.mortarNext - now > 1.0f)
		return false;
	if (m_turretAttack.rocketApproach)
	{
		if (canUseRocket && !m_pSchedules->isEmpty() && now < m_turretAttack.fireMoveUntil)
			return true;
		m_turretAttack.rocketApproach = false;
		if (canUseRocket && handleEmpiresTurretRocketFallback(turret, threat.range, health, false))
			return true;
	}
	// TODO 74: On Lv3 MG turrets (or when mortar lacks safe out-of-range reach), fire guided RPG
	// directly from outside range before spending a 1000-sample mortar arc search.
	if (weaponChoice == EmpiresThreatMap::GrenadierTurretWeapon::RPG)
	{
		if (handleEmpiresTurretRocketFallback(turret, threat.range, health, !m_turretAttack.outOfReachLogged))
			return true;
		if (!mortarUsable || maxReach(origin.z) < threat.range + 80.0f)
		{
			m_turretAttack.outOfReachLogged = true;
			m_turretAttack.mortarNext = now + 10.0f;
			return false;
		}
	}
	if (weaponChoice == EmpiresThreatMap::GrenadierTurretWeapon::NONE)
		return false;

	const Vector target(threatOrigin.x, threatOrigin.y, target_z);
	auto clearArc = [&](const Vector& eye, Vector& hitPoint) {
		QAngle angles;
		Vector launchOrigin;
		return findEmpiresMortarAim(eye, target, true, angles, launchOrigin, hitPoint);
	};

	// The walk ends up to ~64 short of the spot, so fire anywhere past the range itself.
	const float inner = threat.range + 30.0f;
	const float outer = (std::min)(threat.range + 450.0f, maxReach(origin.z) - 20.0f);
	if (distance >= threat.range + 5.0f && distance <= outer &&
		(m_turretAttack.mortarFails == 0 ||
		 origin.DistToSqr(m_turretAttack.failedMortarSpot) > 64.0f * 64.0f))
	{
		if (now < m_turretAttack.mortarNext)
			return true;
		Vector hitPoint;
		if (clearArc(origin + Vector(0, 0, 44), hitPoint))
		{
			// Let the grenadier stop before the action calculates its launch point.
			if (m_turretAttack.settleOrigin.DistTo(origin) > 4.0f)
			{
				m_turretAttack.settleOrigin = origin;
				m_turretAttack.settledSince = now;
				cancelNavigationAttempt("turret-mortar-settle");
				m_pSchedules->freeMemory();
				if (m_navGoal.active)
					endEmpiresNavmeshGoal("drop", "turret-mortar", 0.0f);
			}
			if (now - m_turretAttack.settledSince < 1.0f)
			{
				stopMoving();
				return true;
			}
			m_pSchedules->freeMemory();
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "turret-mortar", 0.0f);
			// CEmpShell stamps m_flSpawn with realtime but fuses on curtime - m_flSpawn > 30.
			// Under host_timescale curtime outruns realtime and every shell bursts at the muzzle.
			if (gpGlobals != nullptr && gpGlobals->curtime - gpGlobals->realtime > 25.0f)
			{
				RCBOT_DIAG("[RCBOT2] turret-mortar unavailable userid=%d reason=timescale-shell-fuse cur-real=%.1f\n",
					userId, gpGlobals->curtime - gpGlobals->realtime);
				m_turretAttack.mortarNext = now + 30.0f;
				return false;
			}
			if (!requestEmpiresMortarAtPointOnce(target, true))
			{
				RCBOT_DIAG("[RCBOT2] turret-mortar unavailable userid=%d\n", userId);
				m_turretAttack.mortarNext = now + 30.0f;
				return false;
			}
			m_turretAttack.mortarWasActive = true;
			RCBOT_DIAG("[RCBOT2] turret-mortar fire userid=%d turret=%d lvl=%d dist=%.0f range=%.0f health=%d bot=(%.0f %.0f %.0f)\n",
				userId, threat.entity, threat.level, distance, threat.range, health, origin.x, origin.y, origin.z);
			return true;
		}
	}

	// Search the ring just outside range, starting from the bot's side.
	if (!m_pSchedules->isEmpty() && now < m_turretAttack.fireMoveUntil)
		return true;
	if (now < m_turretAttack.fireMoveNext)
		return true;
	m_turretAttack.fireMoveNext = now + 3.0f;
	const auto ground = RCBotNavMesh::CollectLocalGroundSamples(threatOrigin,
		threat.range + 650.0f, 0, 0, 100000);
	std::vector<Vector> candidates;
	for (const auto& sample : ground.samples)
	{
		const Vector& spot = sample.origin;
		const float spotDist = empiresNavGoalDistance2D(spot, threatOrigin);
		if (spotDist >= inner &&
			spotDist <= (std::min)(threat.range + 450.0f, maxReach(spot.z) - 20.0f) &&
			spot.DistToSqr(origin) > 64.0f * 64.0f &&
			spot.DistToSqr(m_turretAttack.lastFireSpot) > 64.0f * 64.0f &&
			(m_turretAttack.mortarFails == 0 ||
			 spot.DistToSqr(m_turretAttack.failedMortarSpot) > 64.0f * 64.0f))
			candidates.push_back(spot);
	}
	std::sort(candidates.begin(), candidates.end(), [&](const Vector& a, const Vector& b) {
		return a.DistToSqr(origin) < b.DistToSqr(origin);
	});
	int arcFails = 0, routeFails = 0;
	Vector firstHit(0, 0, 0);
	for (const Vector& spot : candidates)
	{
		Vector hitPoint;
		if (!clearArc(spot + Vector(0, 0, 44), hitPoint))
		{
			if (arcFails++ == 0)
				firstHit = hitPoint;
			continue;
		}
		RCBotNavMesh::Path path;
		if (RCBotNavMesh::BuildPath(origin, spot, path, this) != RCBotNavMesh::PathResult::SUCCESS)
		{
			++routeFails;
			continue;
		}
		if (m_navGoal.active)
			endEmpiresNavmeshGoal("drop", "turret-mortar", 0.0f);
		if (!requestNavigation(spot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			break;
		m_turretAttack.lastFireSpot = spot;
		m_turretAttack.fireMoveUntil = now + 30.0f;
		m_turretAttack.outOfReachLogged = false;
		RCBOT_DIAG("[RCBOT2] turret-mortar move userid=%d turret=%d lvl=%d to=(%.0f %.0f %.0f) spot_dist=%.0f\n",
			userId, threat.entity, threat.level, spot.x, spot.y, spot.z, empiresNavGoalDistance2D(spot, threatOrigin));
		return true;
	}
	const bool firstNoSpot = !m_turretAttack.outOfReachLogged;
	if (firstNoSpot)
		RCBOT_DIAG("[RCBOT2] turret-mortar no-spot userid=%d turret=%d lvl=%d range=%.0f reach=%.0f dist=%.0f bot=(%.0f %.0f %.0f) candidates=%zu arc_fail=%d route_fail=%d first_hit=(%.0f %.0f %.0f)\n",
			userId, threat.entity, threat.level, threat.range, maxReach(origin.z), distance, origin.x, origin.y, origin.z,
			candidates.size(), arcFails, routeFails, firstHit.x, firstHit.y, firstHit.z);
	m_turretAttack.outOfReachLogged = true;
	if (canUseRocket)
	{
		if (handleEmpiresTurretRocketFallback(turret, threat.range, health, firstNoSpot))
			return true;
	}
	m_turretAttack.mortarNext = now + 10.0f;
	return false;
}

// Infantry attacking enemy buildings and enemy CV (TODO 3.23):
// - Grenadier: RPG on direct sight (220..2600 HU) and mortar fallback (600..3400 HU).
// - Rifleman: sticky grenade throw on close buildings/CV (<= 420 HU with clear LOS).
// - Scout: hold IN_USE on close unsabotaged enemy buildings (CEmpBuilding::Use 0x61e438).
namespace
{
constexpr float kScoutStunApproach = 1200.0f; // a visible enemy vehicle this close: walk up to it
constexpr float kScoutStunThrow = 250.0f;    // throw the sticky stun from here
constexpr float kScoutStunGiveUp = 1500.0f;  // vehicle drove off
constexpr float kScoutStunMaxChaseSpeed = 150.0f;

bool ScoutStunTargetTooFast(edict_t* vehicle, float distance)
{
	return distance > kScoutStunThrow && EmpiresVehicleExceedsSpeed(vehicle, kScoutStunMaxChaseSpeed);
}
}

void CBotEmpires::abortEmpiresBuildingAction(const char* reason)
{
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const int userId = engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1;
	if (m_buildingAttack.mode != 0)
		RCBOT_DIAG("[RCBOT2] building-action abort userid=%d mode=%d reason=%s\n",
			userId, m_buildingAttack.mode, reason != nullptr ? reason : "unknown");
	if (m_pButtons != nullptr)
	{
		m_pButtons->letGo(IN_ATTACK);
		m_pButtons->letGo(IN_USE);
	}
	m_iButtons &= ~(IN_ATTACK | IN_USE);
	m_buildingAttack.target = nullptr;
	m_buildingAttack.mode = 0;
	m_seismic.active = false;
	m_seismic.running = false;
	m_grenadeVehicle.active = false;
	m_buildingAttack.until = 0.0f;
	m_buildingAttack.pressUntil = 0.0f;
	m_seismic.holdUntil = 0.0f;
	m_buildingAttack.thrown = false;
	m_buildingAttack.next = now + 1.5f;
	holsterEmpiresGrenadeIfHeld(reason != nullptr ? reason : "abort");
}

void CBotEmpires::armEmpiresRocket(edict_t* target, edict_t* launcher, int ammoType, const QAngle& aim, int health,
	const char* rpgName)
{
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::MORTAR_OR_GUIDED_RPG, "building-rpg");
	if (isEmpiresCommanderMoveActive() && engine != nullptr)
	{
		m_commanderMove.failed = true;
		m_commanderMove.stuck = true;
		m_commanderMove.retryAt = engine->Time() + 8.0f;
		m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
	}
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "building-rpg", 0.0f);
	haltEmpiresFootLocomotion("building-rpg");
	m_turretAttack.rocketTarget = target;
	m_turretAttack.rocketWeapon = launcher;
	m_turretAttack.rocketAim.x = EmpiresActionArbitration::NormalizePitchDeg(aim.x);
	m_turretAttack.rocketAim.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(aim.y);
	m_turretAttack.rocketAim.z = 0.0f;
	{
		Vector aimFwd;
		AngleVectors(m_turretAttack.rocketAim, &aimFwd);
		setLookVector(getEyePosition() + aimFwd * 256.0f); // LOOK_VECTOR reads this one, unset it is the map origin
		setLookAt(getLookVector());
		setLookAtTask(LOOK_VECTOR);
		m_vViewAngles = m_turretAttack.rocketAim;
	}
	m_turretAttack.rocketAmmoType = ammoType;
	m_turretAttack.rocketAmmo = getAmmo(ammoType);
	m_turretAttack.rocketHealth = health;
	{
		float total = 0.0f;
		const char* cls = target != nullptr ? target->GetClassName() : nullptr;
		if (IsEmpiresVehicleClassName(cls) &&
			EmpiresVehicleDamageTotal(target, total))
			m_turretAttack.rocketHealth = static_cast<int>(total);
	}
	m_turretAttack.rocketFired = false;
	m_turretAttack.rocketApproach = false;
	m_turretAttack.rocketIsThreat = false;
	m_turretAttack.rocketUntil = gpGlobals->curtime + 10.0f;
	selectWeaponName(rpgName);
}

// Commander orders and roam goals ran before the RPG path: a grenadier sent to a spotted APC walked up
// to it and died to its gun without a shot (crossroads 194708, 5v5 APC rush). Scan twice a second.
// Also prioritizes enemy vehicles actively spotted by human teammates (emp_menu_command 19/16/18)
// within ~3400 HU using RPG (clear projectile fire-line) or safe mortar arc, while preserving
// close-range self-defense (< 400 HU) and EmpiresActionOwner discipline.
bool CBotEmpires::handleEmpiresRocketVehicle()
{
	if (m_rpg.vehicleActive)
	{
		if (m_turretAttack.rocketUntil > 0.0f)
			return true;
		m_rpg.vehicleActive = false;
	}
	if ((!rcbot_empires_grenadier_rpg_vehicle_priority.GetBool() &&
		 !rcbot_empires_human_tank_spot_priority.GetBool()) ||
		gpGlobals == nullptr || engine == nullptr ||
		m_pSchedules == nullptr || m_pEdict == nullptr || m_pEdict->IsFree() || !isAlive())
		return false;
	// Wave 2: explicit human commander orders override grenadier_rpg_vehicle_priority
	// unless the human commander explicitly ordered Attack-Target on that exact vehicle.
	int humanOrderType = 0;
	int humanOrderTargetEnt = 0;
	const bool strictHumanOrder = hasActiveHumanCommanderOrder(&humanOrderType, &humanOrderTargetEnt);
	if (strictHumanOrder && humanOrderType != EmpiresPriority::kOrderAttackTarget)
		return false;
	const float now = gpGlobals->curtime;
	if (m_turretAttack.rocketUntil > 0.0f || isEmpiresMortarActionActive() || m_buildingAttack.mode != 0)
		return false;

	// While briefly advancing to open an RPG fire-line on a human-spotted vehicle,
	// drop immediately if a close infantry threat (< 400 HU) appears or the tank dies/expires.
	if (m_rpg.spottedTargetEnt > 0 && now < m_rpg.spottedAdvanceUntil)
	{
		const bool closeThreatNow = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr &&
			EmpiresVehiclePlayerVehicle(this, m_pEnemy.get()) < 0 &&
			(CBotGlobals::entityOrigin(m_pEnemy.get()) - getOrigin()).Length2D() <
				EmpiresTankSpot::kCloseThreatSelfDefenseDist;
		edict_t* spVeh = (m_rpg.spottedTargetEnt > gpGlobals->maxClients && m_rpg.spottedTargetEnt < gpGlobals->maxEntities) ?
			engine->PEntityOfEntIndex(m_rpg.spottedTargetEnt) : nullptr;
		const bool stillSpotted = spVeh != nullptr && !spVeh->IsFree() &&
			spVeh->m_NetworkSerialNumber == m_rpg.spottedTargetSerial &&
			EmpiresIsVehicleHumanSpotted(getTeam(), spVeh);
		if (closeThreatNow || !stillSpotted)
		{
			m_rpg.spottedTargetEnt = 0;
			m_rpg.spottedTargetSerial = 0;
			m_rpg.spottedAdvanceUntil = 0.0f;
		}
		else if (now < m_rpg.vehicleNext && !m_pSchedules->isEmpty())
		{
			return true;
		}
	}

	if (now < m_rpg.vehicleNext || now < m_buildingAttack.next)
		return false;
	// Central ownership gate: higher-priority modes (CV entry, vehicle, Lawliet, barracks repair)
	// must never be interrupted by vehicle-RPG/mortar arming (28-bot audit 144503).
	const EmpiresActionArbitration::EvaluationResult curEval = evaluateEmpiresActionOwner();
	const bool higherOwnerBlocks = curEval.owner != EmpiresActionOwner::NONE &&
		curEval.capabilities.priorityRank <
			EmpiresActionArbitration::CapabilitiesFor(EmpiresActionOwner::MORTAR_OR_GUIDED_RPG).priorityRank;
	if (higherOwnerBlocks)
		return false;
	m_rpg.vehicleNext = now + 0.5f;
	if (EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return false;
	int classId = -1;
	bool desired = false, desiredKnown = false;
	const char* prop = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, desired, desiredKnown, prop) || classId != EMP_CLASS_GRENADIER)
		return false;
	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	const int enemyTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
	const char* rpgName = team == EMP_TEAM_BE ? "weapon_emp_imp_rpg" : "weapon_emp_nf_rpg";
	const char* mortarName = team == EMP_TEAM_BE ? "weapon_emp_imp_mortar" : "weapon_emp_nf_mortar";

	edict_t* launcher = nullptr;
	int rpgAmmoType = -1;
	edict_t* mortarWeapon = nullptr;
	int mortarAmmoType = -1;
	if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
	{
		for (int slot = 0; slot < MAX_WEAPONS; ++slot)
		{
			edict_t* weapon = EmpiresCarriedWeapon(weapons[slot]);
			if (weapon == nullptr || weapon->GetClassName() == nullptr)
				continue;
			if (launcher == nullptr && std::strcmp(weapon->GetClassName(), rpgName) == 0)
			{
				launcher = weapon;
				int secondary = -1;
				CClassInterface::getAmmoTypes(launcher, &rpgAmmoType, &secondary);
			}
			else if (mortarWeapon == nullptr && std::strcmp(weapon->GetClassName(), mortarName) == 0)
			{
				mortarWeapon = weapon;
				int secondary = -1;
				CClassInterface::getAmmoTypes(mortarWeapon, &mortarAmmoType, &secondary);
			}
		}
	}
	const int rpgAmmo = (launcher != nullptr && rpgAmmoType >= 0) ? getAmmo(rpgAmmoType) : 0;
	const int mortarAmmo = (mortarWeapon != nullptr && mortarAmmoType >= 0) ? getAmmo(mortarAmmoType) : 0;

	const Vector origin = getOrigin();
	const Vector eye = getEyePosition();

	// Survival protection: check for immediate lethal close-quarters infantry threat (< 400 HU with LOS)
	// or active critical survival cover.
	bool hasCloseInfantryThreat = false;
	float closeThreatDist = 1.0e9f;
	if (hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr &&
		EmpiresVehiclePlayerVehicle(this, m_pEnemy.get()) < 0)
	{
		const float d = (CBotGlobals::entityOrigin(m_pEnemy.get()) - origin).Length2D();
		if (d < closeThreatDist)
		{
			hasCloseInfantryThreat = true;
			closeThreatDist = d;
		}
	}
	for (const EmpiresSnapshotPlayer& sp : GetEmpiresWorldSnapshot().players)
	{
		if (!sp.alive || sp.team != enemyTeam || sp.edict == nullptr || sp.edict->IsFree())
			continue;
		if (EmpiresVehiclePlayerVehicle(this, sp.edict) >= 0)
			continue;
		const float d = (sp.origin - origin).Length2D();
		if (d < EmpiresTankSpot::kCloseThreatSelfDefenseDist && d < closeThreatDist && isVisible(sp.edict))
		{
			hasCloseInfantryThreat = true;
			closeThreatDist = d;
		}
	}
	const bool inCriticalSurvivalCover = now < m_hurtCover.meshCoverUntil ||
		m_shaken.active || m_hurtCover.coverScheduleActive;

	// Pass 1: Human-spotted enemy vehicles (strictly prioritized over normal infantry & unspotted targets).
	if (rcbot_empires_human_tank_spot_priority.GetBool())
	{
		SyncAndPruneTeamSpottedVehicles(team, now);
		const EmpiresTankSpot::HumanSpottedVehicleTable& spotTable = s_humanSpottedVehicles[team];

		edict_t* bestSpotVeh = nullptr;
		int bestSpotSerial = 0;
		EmpiresTankSpot::GrenadierDecisionResult bestSpotDec;
		QAngle bestSpotRpgAim;
		Vector bestSpotMortarPoint(0.0f, 0.0f, 0.0f);
		float bestSpotDist = 1.0e9f;
		float bestSpotFriendDist = 1.0e9f;

		const bool mortarGloballyUsable = rcbot_empires_grenadier_mortar.GetBool() &&
			!empiresMortarUnusable() && now >= m_rpg.spottedMortarNext && mortarWeapon != nullptr && mortarAmmo > 0;
		const bool canAdvance = curEval.owner == EmpiresActionOwner::NONE ||
			(!strictHumanOrder && curEval.owner == EmpiresActionOwner::COMMANDER_MOVE);

		for (int i = 0; i < EmpiresTankSpot::kMaxTeamSpots; ++i)
		{
			const EmpiresTankSpot::SpottedVehicleEntry& entry = spotTable.slots[i];
			if (!entry.active)
				continue;
			edict_t* veh = engine->PEntityOfEntIndex(entry.entIndex);
			if (veh == nullptr || veh->IsFree() || veh->m_NetworkSerialNumber != entry.serial ||
				!EmpiresVehicleAlive(this, veh))
				continue;
			if (strictHumanOrder && !EmpiresPriority::HumanOrderAllowsRpgVehicleInterrupt(
					true, humanOrderType, humanOrderTargetEnt, entry.entIndex))
				continue;

			const Vector vehPos = CBotGlobals::entityOrigin(veh);
			const float dist = empiresNavGoalDistance2D(origin, vehPos);
			if (dist > EmpiresTankSpot::kGrenadierEngageRange)
				continue;

			QAngle rpgAim;
			// Verified against bot_empires_fire_line.h: empiresTurretRocketAim uses kMaskEmpiresProjectile
			// (0x42c0608b), which blocks CONTENTS_GRATE and solid walls so rockets never fire into grates.
			const bool rpgClear = launcher != nullptr && rpgAmmo > 0 &&
				dist >= EmpiresTankSpot::kRpgMinRange && dist <= EmpiresTankSpot::kRpgDirectMaxRange &&
				empiresTurretRocketAim(eye, m_pEdict, veh, rpgAim, true);

			bool mortarArcClear = false;
			float nearestFriend = 1.0e9f;
			const Vector impactPoint = vehPos + Vector(0.0f, 0.0f, 24.0f);
			if (!rpgClear && mortarGloballyUsable &&
				dist >= EmpiresTankSpot::kMortarMinRange && dist <= EmpiresTankSpot::kMortarMaxRange)
			{
				for (const EmpiresSnapshotPlayer& fp : GetEmpiresWorldSnapshot().players)
				{
					if (fp.alive && fp.team == team)
						nearestFriend = (std::min)(nearestFriend, (fp.origin - impactPoint).Length());
				}
				if (nearestFriend >= EmpiresTankSpot::kMortarFriendlySafeDist)
				{
					QAngle mortarAngles;
					Vector launch, hit;
					mortarArcClear = findEmpiresMortarAim(
						origin + Vector(0.0f, 0.0f, 44.0f), impactPoint, true, mortarAngles, launch, hit);
				}
			}

			EmpiresTankSpot::GrenadierDecisionInput din;
			din.isGrenadier = true;
			din.aliveOnFoot = true;
			din.featureEnabled = true;
			din.higherOwnerBlocks = higherOwnerBlocks;
			din.strictHumanOrderBlocks = false;
			din.inCriticalSurvivalCover = inCriticalSurvivalCover;
			din.hasCloseInfantryThreat = hasCloseInfantryThreat;
			din.closeThreatDist = closeThreatDist;
			din.hasSpottedVehicle = true;
			din.vehicleDist = dist;
			din.rpgAmmo = rpgAmmo;
			din.rpgFireLineClear = rpgClear;
			din.mortarAmmo = mortarAmmo;
			din.mortarUsable = mortarGloballyUsable;
			din.mortarArcClear = mortarArcClear;
			din.nearestFriendlyToImpact = nearestFriend;
			din.canAdvanceForLine = canAdvance;

			const EmpiresTankSpot::GrenadierDecisionResult dec =
				EmpiresTankSpot::DecideGrenadierSpottedVehicleAction(din);

			if (dec.action == EmpiresTankSpot::SpottedAction::SelfDefense)
			{
				m_rpg.spottedTargetEnt = 0;
				m_rpg.spottedTargetSerial = 0;
				m_rpg.spottedAdvanceUntil = 0.0f;
				return false;
			}
			const int rank = EmpiresTankSpot::SpottedActionPriorityRank(dec.action);
			const int bestRank = EmpiresTankSpot::SpottedActionPriorityRank(bestSpotDec.action);
			if (rank > bestRank || (rank > 0 && rank == bestRank && dist < bestSpotDist))
			{
				bestSpotVeh = veh;
				bestSpotSerial = entry.serial;
				bestSpotDec = dec;
				bestSpotRpgAim = rpgAim;
				bestSpotMortarPoint = impactPoint;
				bestSpotDist = dist;
				bestSpotFriendDist = nearestFriend;
			}
		}

		if (bestSpotVeh != nullptr)
		{
			const int bestVehIdx = engine->IndexOfEdict(bestSpotVeh);
			if (bestSpotDec.action == EmpiresTankSpot::SpottedAction::FireRpg)
			{
				m_rpg.spottedTargetEnt = 0;
				m_rpg.spottedTargetSerial = 0;
				m_rpg.spottedAdvanceUntil = 0.0f;
				if (m_commanderMove.routeIssued && !m_commanderMove.finished && !m_commanderMove.failed)
				{
					cancelNavigationAttempt("spotted-tank-rpg");
					m_commanderMove.failed = true;
					m_commanderMove.stuck = true;
					m_commanderMove.retryAt = engine->Time() + 8.0f;
					m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
				}
				armEmpiresRocket(bestSpotVeh, launcher, rpgAmmoType, bestSpotRpgAim, 0, rpgName);
				m_rpg.vehicleActive = true;
				RCBOT_DIAG("[RCBOT2] spotted-tank engage mode=rpg userid=%d target=%d dist=%.0f ammo=%d reason=%s\n",
					engine->GetPlayerUserId(m_pEdict), bestVehIdx, bestSpotDist, rpgAmmo, bestSpotDec.reason);
				return true;
			}
			if (bestSpotDec.action == EmpiresTankSpot::SpottedAction::FireMortar)
			{
				m_rpg.spottedTargetEnt = 0;
				m_rpg.spottedTargetSerial = 0;
				m_rpg.spottedAdvanceUntil = 0.0f;
				if (m_commanderMove.routeIssued && !m_commanderMove.finished && !m_commanderMove.failed)
				{
					cancelNavigationAttempt("spotted-tank-mortar");
					m_commanderMove.failed = true;
					m_commanderMove.stuck = true;
					m_commanderMove.retryAt = engine->Time() + 8.0f;
					m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
				}
				takeEmpiresMovement("spotted-tank-mortar");
				stopMoving();
				if (requestEmpiresMortarAtPointOnce(bestSpotMortarPoint, true))
				{
					m_rpg.spottedMortarNext = now + 5.5f;
					RCBOT_DIAG("[RCBOT2] spotted-tank engage mode=mortar userid=%d target=%d dist=%.0f ammo=%d friend_dist=%.0f reason=%s\n",
						engine->GetPlayerUserId(m_pEdict), bestVehIdx, bestSpotDist, mortarAmmo,
						bestSpotFriendDist < 1.0e8f ? bestSpotFriendDist : -1.0f, bestSpotDec.reason);
					return true;
				}
			}
			if (bestSpotDec.action == EmpiresTankSpot::SpottedAction::AdvanceForRpg)
			{
				const Vector vehPos = CBotGlobals::entityOrigin(bestSpotVeh);
				Vector back = origin - vehPos;
				back.z = 0.0f;
				const float backLen = back.Length2D();
				if (backLen > 1.0f)
					back /= backLen;
				const float standoff = (std::min)(900.0f, (std::max)(500.0f, bestSpotDist - 400.0f));
				Vector approachPt = vehPos + back * standoff;
				if (RCBotNavMesh::IsLoaded())
				{
					Vector snapped;
					if (RCBotNavMesh::ClosestPointOnMesh(approachPt, 600.0f, snapped))
						approachPt = snapped;
				}
				if (!strictHumanOrder && isEmpiresCommanderMoveActive())
				{
					cancelNavigationAttempt("spotted-tank-advance");
					m_commanderMove.failed = true;
					m_commanderMove.stuck = true;
					m_commanderMove.retryAt = engine->Time() + 8.0f;
					m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
				}
				if (m_navGoal.active)
					endEmpiresNavmeshGoal("drop", "spotted-tank-advance", 0.0f);
				const bool needNewRoute = m_rpg.spottedTargetEnt != bestVehIdx ||
					m_rpg.spottedTargetSerial != bestSpotSerial ||
					now >= m_rpg.spottedAdvanceUntil ||
					m_pSchedules->isEmpty();
				if (needNewRoute)
				{
					m_pSchedules->freeMemory();
					m_pSchedules->addFront(new CBotGotoOriginSched(approachPt));
					m_rpg.spottedTargetEnt = bestVehIdx;
					m_rpg.spottedTargetSerial = bestSpotSerial;
					m_rpg.spottedAdvanceUntil = now + 4.0f;
					RCBOT_DIAG("[RCBOT2] spotted-tank engage mode=advance userid=%d target=%d dist=%.0f ammo=%d reason=%s\n",
						engine->GetPlayerUserId(m_pEdict), bestVehIdx, bestSpotDist, rpgAmmo, bestSpotDec.reason);
				}
				return true;
			}
		}
	}

	// Pass 2: Standard unspotted enemy vehicle RPG priority (existing path, extended to CVs/jeeps).
	if (!rcbot_empires_grenadier_rpg_vehicle_priority.GetBool() || launcher == nullptr || rpgAmmo <= 0)
		return false;
	if (hasCloseInfantryThreat && closeThreatDist < EmpiresTankSpot::kCloseThreatSelfDefenseDist)
		return false;
	edict_t* best = nullptr;
	QAngle bestAim;
	float bestDist = 2600.0f;
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* e = INDEXENT(index);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr || e->GetUnknown() == nullptr ||
			!IsEmpiresVehicleClassName(e->GetClassName()))
			continue;
		int vTeam = -1;
		if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) || vTeam != enemyTeam || !EmpiresVehicleAlive(this, e))
			continue;
		if (strictHumanOrder && !EmpiresPriority::HumanOrderAllowsRpgVehicleInterrupt(
			true, humanOrderType, humanOrderTargetEnt, index))
			continue;
		const float dist = empiresNavGoalDistance2D(origin, CBotGlobals::entityOrigin(e));
		if (dist < 300.0f || dist >= bestDist)
			continue;
		QAngle aim;
		if (!empiresTurretRocketAim(eye, m_pEdict, e, aim, true))
			continue;
		best = e;
		bestAim = aim;
		bestDist = dist;
	}
	if (best == nullptr)
		return false;
	if (m_commanderMove.routeIssued && !m_commanderMove.finished && !m_commanderMove.failed)
	{
		// Keep the order: marked stuck, the existing retry plans it again from here after the shot.
		cancelNavigationAttempt("rocket-vehicle");
		m_commanderMove.failed = true;
		m_commanderMove.stuck = true;
		m_commanderMove.retryAt = engine->Time() + 8.0f;
		m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
	}
	armEmpiresRocket(best, launcher, rpgAmmoType, bestAim, 0, rpgName);
	m_rpg.vehicleActive = true;
	RCBOT_DIAG("[RCBOT2] rocket-vehicle armed userid=%d target=%d dist=%.0f health=%d ammo=%d\n",
		engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(best), bestDist, m_turretAttack.rocketHealth,
		m_turretAttack.rocketAmmo);
	return true;
}

// Like handleEmpiresRocketVehicle for the two grenade classes: the checks in handleEmpiresBuildingAttack
// ran only without an order and goal (30-bot match 20261204-023742: 2 approaches, 0 throws).
bool CBotEmpires::handleEmpiresGrenadeVehicle()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pSchedules == nullptr || m_pEdict == nullptr ||
		m_pEdict->IsFree() || !isAlive())
		return false;
	const float now = gpGlobals->curtime;
	trackEmpiresGrenadeVehicle(now);
	if (m_grenadeVehicle.active)
	{
		if (m_buildingAttack.mode != 0 && handleEmpiresBuildingAttack())
			return true;
		m_grenadeVehicle.active = false;
		// A stun needs 6 s to go off and lasts 10 s: no second one on top (it has only two).
		int thrownClass = -1;
		bool thrownDesired = false, thrownKnown = false;
		const char* thrownProp = nullptr;
		const bool stunThrown = m_grenadeVehicle.hitAt > now + 5.0f &&
			readEmpiresClass(m_pEdict, thrownClass, thrownDesired, thrownKnown, thrownProp) && thrownClass == EMP_CLASS_SCOUT;
		// Rifleman sticky grenade backoff: step back to >= 420 HU so we don't blow ourselves up on the tank.
		if (!stunThrown)
		{
			const Vector myPos = getOrigin();
			const int enemyTeam = getTeam() == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* ve = INDEXENT(i);
				const char* vcls = ve != nullptr && !ve->IsFree() ? ve->GetClassName() : nullptr;
				if (vcls == nullptr ||
					(std::strcmp(vcls, "emp_vehicle") != 0 &&
					 std::strcmp(vcls, enemyTeam == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander") != 0))
					continue;
				const Vector vpos = CBotGlobals::entityOrigin(ve);
				Vector away = myPos - vpos;
				away.z = 0.0f;
				const float d = away.Length2D();
				if (d < 420.0f && d > 1.0f)
				{
					away /= d;
					setMoveTo(vpos + away * 450.0f);
					break;
				}
			}
		}
		m_grenadeVehicle.next = now + (stunThrown ? 14.0f : 1.5f);
		return false;
	}
	if (!rcbot_empires_infantry_vehicle_grenades.GetBool() || now < m_grenadeVehicle.next ||
		now < m_buildingAttack.next)
		return false;
	m_grenadeVehicle.next = now + 0.5f;
	int classId = -1;
	bool desired = false, desiredKnown = false;
	const char* prop = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, desired, desiredKnown, prop) ||
		(classId != EMP_CLASS_SCOUT && classId != EMP_CLASS_RIFLEMAN))
		return false;
	if (m_buildingAttack.mode != 0 || m_shaken.active || now < m_hurtCover.meshCoverUntil ||
		EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return false;
	const EmpiresActionArbitration::EvaluationResult curEval = evaluateEmpiresActionOwner();
	if (curEval.owner == EmpiresActionOwner::MEDIC_SEEK_WAIT ||
		curEval.owner == EmpiresActionOwner::COVER ||
		(curEval.owner != EmpiresActionOwner::NONE &&
			curEval.capabilities.priorityRank <
				EmpiresActionArbitration::CapabilitiesFor(EmpiresActionOwner::OBJECTIVE_ATTACK).priorityRank))
		return false;
	int humanOrderType = 0;
	int humanOrderTargetEnt = 0;
	const bool strictHumanOrder = hasActiveHumanCommanderOrder(&humanOrderType, &humanOrderTargetEnt);
	if (strictHumanOrder && humanOrderType != EmpiresPriority::kOrderAttackTarget)
		return false;

	const bool scout = classId == EMP_CLASS_SCOUT;
	const int team = getTeam();
	const int enemyTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
	const char* grenade = nullptr;
	int ammoType = -1;
	if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
		for (int slot = 0; slot < MAX_WEAPONS && grenade == nullptr; ++slot)
		{
			edict_t* weapon = EmpiresCarriedWeapon(weapons[slot]);
			const char* wc = weapon != nullptr ? weapon->GetClassName() : nullptr;
			if (wc == nullptr || std::strstr(wc, "sticky") == nullptr)
				continue;
			// NF spells it "..._sticky_Stun_grenade".
			const bool stun = std::strstr(wc, "sticky_stun") != nullptr || std::strstr(wc, "sticky_Stun") != nullptr;
			if (stun != scout)
				continue;
			grenade = wc;
			int secondary = -1;
			CClassInterface::getAmmoTypes(weapon, &ammoType, &secondary);
		}
	if (grenade == nullptr || ammoType < 0 || getAmmo(ammoType) <= 0)
	{
		m_grenadeVehicle.next = now + 2.0f;
		if (now >= m_grenadeVehicle.logAt)
		{
			m_grenadeVehicle.logAt = now + 60.0f;
			RCBOT_DIAG("[RCBOT2] vehicle-grenade skip userid=%d scout=%d reason=%s dist=-1\n",
				engine->GetPlayerUserId(m_pEdict), scout ? 1 : 0, grenade == nullptr ? "no-weapon" : "no-ammo");
		}
		return false;
	}

	EmpiresSkirmishLogic::VehicleGrenadeInput base;
	base.scout = scout;
	const int maxHealth = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetMaxHealth() : 100;
	base.healthFraction = m_pPlayerInfo != nullptr && maxHealth > 0 ?
		static_cast<float>(m_pPlayerInfo->GetHealth()) / static_cast<float>(maxHealth) : 1.0f;
	if (m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY))
		base.enemyInfantryDist = distanceFrom(m_pEnemy.get());
	const Vector origin = getOrigin();
	const Vector eye = getEyePosition();
	edict_t* best = nullptr;
	float bestDist = scout ? EmpiresSkirmishLogic::kScoutVehicleApproach : EmpiresSkirmishLogic::kRiflemanVehicleApproach;
	const char* blocked = nullptr;
	float blockedDist = 0.0f;
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* e = INDEXENT(index);
		const char* cls = e != nullptr && !e->IsFree() && e->GetUnknown() != nullptr ? e->GetClassName() : nullptr;
		if (cls == nullptr)
			continue;
		const bool isCv = std::strcmp(cls, enemyTeam == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander") == 0;
		if (!isCv && std::strcmp(cls, "emp_vehicle") != 0)
			continue;
		int vTeam = -1;
		if (!isCv && (!readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) || vTeam != enemyTeam))
			continue;
		const Vector at = CBotGlobals::entityOrigin(e);
		const float dist = empiresNavGoalDistance2D(origin, at);
		if (dist >= bestDist || !EmpiresVehicleAlive(this, e) ||
			(strictHumanOrder && humanOrderTargetEnt != index))
			continue;
		QAngle aim;
		if (!empiresTurretRocketAim(eye, m_pEdict, e, aim, true))
		{
			if (blocked == nullptr)
			{
				blocked = "no-sight";
				blockedDist = dist;
			}
			continue;
		}

		EmpiresSkirmishLogic::VehicleGrenadeInput in = base;
		in.dist = dist;
		in.vehicleSpeed = EmpiresVehicleExceedsSpeed(e, EmpiresSkirmishLogic::kVehicleChaseMaxSpeed) ?
			EmpiresSkirmishLogic::kVehicleChaseMaxSpeed + 1.0f : 0.0f;
		in.alreadyStunned = scout && EmpiresVehicleStunLeft(e) > 0.0f;
		bool manned = false;
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			edict_t* p = INDEXENT(i);
			IPlayerInfo* info = p != nullptr && !p->IsFree() && p != m_pEdict && playerinfomanager != nullptr ?
				playerinfomanager->GetPlayerInfo(p) : nullptr;
			if (info == nullptr || !info->IsConnected() || info->IsDead())
				continue;
			if (info->GetTeamIndex() == enemyTeam)
			{
				manned = manned || EmpiresVehiclePlayerVehicle(this, p) == index;
				continue;
			}
			if (info->GetTeamIndex() != team)
				continue;
			if (empiresNavGoalDistance2D(origin, CBotGlobals::entityOrigin(p)) < 700.0f)
				in.allyNear = true;
			CBot* mate = CBots::getBotPointer(p);
			if (mate != nullptr && mate->inUse())
			{
				CBotEmpires* emp = static_cast<CBotEmpires*>(mate);
				if (emp->m_grenadeVehicle.active && emp->m_buildingAttack.target.get() == e)
					++in.othersOnTarget;
			}
		}
		if (manned)
		{
			int turretIndex = -1;
			edict_t* turret = readEmpiresEntityHandleProperty(e, "m_hTurret", 0, turretIndex) && turretIndex > 0 ?
				INDEXENT(turretIndex) : nullptr;
			ICollideable* gun = turret != nullptr && !turret->IsFree() ? turret->GetCollideable() : e->GetCollideable();
			if (gun != nullptr)
			{
				const float toMe = RAD2DEG(std::atan2(origin.y - at.y, origin.x - at.x));
				in.gunOnBot = std::fabs(AngleNormalize(gun->GetCollisionAngles().y - toMe)) < 40.0f;
			}
		}
		if (const char* reason = EmpiresSkirmishLogic::VehicleGrenadeBlock(in))
		{
			blocked = reason;
			blockedDist = dist;
			continue;
		}
		best = e;
		bestDist = dist;
	}
	if (best == nullptr)
	{
		if (blocked != nullptr && now >= m_grenadeVehicle.logAt)
		{
			m_grenadeVehicle.logAt = now + 10.0f;
			RCBOT_DIAG("[RCBOT2] vehicle-grenade skip userid=%d scout=%d reason=%s dist=%.0f\n",
				engine->GetPlayerUserId(m_pEdict), scout ? 1 : 0, blocked, blockedDist);
		}
		return false;
	}

	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::OBJECTIVE_ATTACK, "vehicle-grenade");
	if (m_commanderMove.routeIssued && !m_commanderMove.finished && !m_commanderMove.failed)
	{
		// Keep the order: marked stuck, the existing retry plans it again from here after the throw.
		cancelNavigationAttempt("vehicle-grenade");
		m_commanderMove.failed = true;
		m_commanderMove.stuck = true;
		m_commanderMove.retryAt = engine->Time() + 8.0f;
		m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
	}
	takeEmpiresMovement("vehicle-grenade");
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "vehicle-grenade", 0.0f);
	// TODO 67: Approach with primary weapon (mode 3) and only draw sticky/stun within
	// kVehicleGrenadeDrawDist (340 HU), throwing inside class distance (mode 1).
	m_buildingAttack.target = best;
	m_buildingAttack.mode = 3;
	m_buildingAttack.until = now + 8.0f;
	m_buildingAttack.pressUntil = 0.0f;
	m_buildingAttack.thrown = false;
	m_grenadeVehicle.active = true;
	m_grenadeVehicle.progressAt = now;
	m_grenadeVehicle.progressDist = bestDist;
	if (EmpiresSkirmishLogic::ShouldDrawVehicleGrenadeAtDistance(bestDist))
		selectWeaponName(grenade);
	RCBOT_DIAG("[RCBOT2] vehicle-grenade start userid=%d scout=%d target=%d dist=%.0f ammo=%d order=%d\n",
		engine->GetPlayerUserId(m_pEdict), scout ? 1 : 0, engine->IndexOfEdict(best), bestDist, getAmmo(ammoType),
		m_commanderMove.stuck ? 1 : 0);
	return true;
}

// Result 7.5 s after the throw (fuse 6 s): vehicle hull and stun, so a log shows hits without a recorder.
void CBotEmpires::trackEmpiresGrenadeVehicle(float now)
{
	if (m_grenadeVehicle.hitAt <= 0.0f || now < m_grenadeVehicle.hitAt)
		return;
	m_grenadeVehicle.hitAt = 0.0f;
	edict_t* e = m_grenadeVehicle.hit.get();
	const bool same = e != nullptr && !e->IsFree();
	const int index = same ? engine->IndexOfEdict(e) : -1;
	float hp = 0.0f;
	if (same)
		EmpiresVehicleDamageTotal(e, hp);
	RCBOT_DIAG("[RCBOT2] vehicle-grenade result userid=%d target=%d gone=%d hp=%.0f->%.0f stun_left=%.1f\n",
		engine->GetPlayerUserId(m_pEdict), index, same ? 0 : 1, m_grenadeVehicle.hpBefore, hp,
		same ? EmpiresVehicleStunLeft(e) : 0.0f);
}

bool CBotEmpires::handleEmpiresBuildingAttack()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pSchedules == nullptr ||
		m_pEdict == nullptr || m_pEdict->IsFree())
		return false;
	if (EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return false;
	if (isEmpiresMortarActionActive() || m_turretAttack.rocketUntil > 0.0f)
		return true;
	const float now = gpGlobals->curtime;
	const int userId = engine->GetPlayerUserId(m_pEdict);

	// Tick active Rifleman sticky throw (mode 1), Scout sabotage (mode 2) or Scout stun approach (mode 3).
	if (m_buildingAttack.mode != 0)
	{
		edict_t* target = m_buildingAttack.target.get();
		const char* targetClass = (target != nullptr && !target->IsFree()) ? target->GetClassName() : nullptr;
		int health = 0;
		const bool isCv = targetClass != nullptr &&
			(std::strcmp(targetClass, "emp_nf_commander") == 0 || std::strcmp(targetClass, "emp_imp_commander") == 0);
		// Vehicles carry m_flTotalHealth, not m_iHealth: a sticky armed on an emp_vehicle was dropped
		// before the throw (logs 20.-21.11.: 2x armed class=emp_vehicle, 0x thrown).
		const bool isVehicleTarget = isCv || (targetClass != nullptr && std::strcmp(targetClass, "emp_vehicle") == 0);
		const bool alive = target != nullptr && !target->IsFree() && targetClass != nullptr &&
			(isVehicleTarget ? EmpiresVehicleAlive(this, target) :
				(readEmpiresEntityIntProperty(target, "m_iHealth", health) && health > 0));
		if (!alive || now >= m_buildingAttack.until)
		{
			if (m_buildingAttack.mode == 3)
				RCBOT_DIAG("[RCBOT2] scout-stun end userid=%d reason=%s\n", userId, alive ? "timeout" : "target-gone");
			else if (m_buildingAttack.mode == 2 && alive && target != nullptr)
			{
				// Sabotage timed out (unreachable +use, wall/prop or non-sabotageable): back off
				// for 30 s instead of freezing in an 8 s loop (canyon 20261128-222418: 13/14 timeouts).
				m_buildingAttack.sabotageSkipEntity = engine->IndexOfEdict(target);
				m_buildingAttack.sabotageSkipUntil = now + 30.0f;
				RCBOT_DIAG("[RCBOT2] stall-escalate who=sabotage stage=1 reason=timeout userid=%d target=%d class=%s dist=%.0f\n",
					userId, m_buildingAttack.sabotageSkipEntity, targetClass != nullptr ? targetClass : "?",
					empiresNavGoalDistance2D(getOrigin(), CBotGlobals::entityOrigin(target)));
			}
			abortEmpiresBuildingAction(alive ? "timeout" : "target-gone");
			return false;
		}
		Vector targetCenter = CBotGlobals::entityOrigin(target);
		if (ICollideable* col = target->GetCollideable())
			targetCenter = col->GetCollisionOrigin() + (col->OBBMins() + col->OBBMaxs()) * 0.5f;
		const float dist = empiresNavGoalDistance2D(getOrigin(), targetCenter);
		if (m_buildingAttack.mode == 3)
		{
			// Scout/rifleman closing in on an enemy vehicle; draw the sticky/stun grenade only once
			// within kVehicleGrenadeDrawDist (340 HU) so the approach stays combat-ready (TODO 67).
			if (dist > kScoutStunGiveUp || ScoutStunTargetTooFast(target, dist))
			{
				RCBOT_DIAG("[RCBOT2] scout-stun lost userid=%d target=%d dist=%.0f\n", userId,
					engine->IndexOfEdict(target), dist);
				abortEmpiresBuildingAction("lost");
				m_buildingAttack.next = now + 3.0f;
				return false;
			}
			setLookAtTask(LOOK_VECTOR, 0.25f);
			setLookVector(targetCenter);
			int closingClass = -1;
			bool closingDesired = false, closingKnown = false;
			const char* closingProp = nullptr;
			const bool closingIsRifleman = readEmpiresClass(m_pEdict, closingClass, closingDesired, closingKnown, closingProp) &&
				closingClass == EMP_CLASS_RIFLEMAN;
			const float throwDist = closingIsRifleman ? EmpiresSkirmishLogic::kRiflemanStickyThrowDist : kScoutStunThrow;
			const auto selectStickyForApproach = [&]() {
				const bool be = getTeam() == EMP_TEAM_BE;
				const bool wantStun = !closingIsRifleman;
				const char* wanted = wantStun ?
					(be ? "weapon_emp_imp_sticky_stun_grenade" : "weapon_emp_nf_sticky_Stun_grenade") :
					(be ? "weapon_emp_imp_sticky_grenade" : "weapon_emp_nf_sticky_grenade");
				if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
				{
					for (int slot = 0; slot < MAX_WEAPONS; ++slot)
					{
						edict_t* w = EmpiresCarriedWeapon(weapons[slot]);
						const char* wc = w != nullptr ? w->GetClassName() : nullptr;
						if (wc == nullptr || std::strstr(wc, "sticky") == nullptr)
							continue;
						const bool isStun = std::strstr(wc, "stun") != nullptr || std::strstr(wc, "Stun") != nullptr;
						if (isStun == wantStun)
						{
							wanted = wc;
							break;
						}
					}
				}
				selectWeaponName(wanted);
			};
			if (EmpiresSkirmishLogic::ShouldDrawVehicleGrenadeAtDistance(dist))
				selectStickyForApproach();
			if (m_grenadeVehicle.active && dist > throwDist)
			{
				// The walk is a straight line: no progress for 1.5 s (wall, ledge, vehicle drives off) ends it.
				if (dist < m_grenadeVehicle.progressDist - 60.0f)
				{
					m_grenadeVehicle.progressDist = dist;
					m_grenadeVehicle.progressAt = now;
				}
				else if (now - m_grenadeVehicle.progressAt > 1.5f)
				{
					RCBOT_DIAG("[RCBOT2] stall-escalate who=vehicle-grenade stage=1 reason=no-progress userid=%d target=%d dist=%.0f\n",
						userId, engine->IndexOfEdict(target), dist);
					abortEmpiresBuildingAction("no-progress");
					m_buildingAttack.next = now + 10.0f;
					return false;
				}
			}
			if (dist > throwDist)
			{
				if (now >= m_killSpawn.nextBlockLog)
				{
					m_killSpawn.nextBlockLog = now + 1.0f;
					RCBOT_DIAG("[RCBOT2] scout-stun closing userid=%d dist=%.0f\n", userId, dist);
				}
				setMoveTo(targetCenter);
				m_sprint.forceUntil = now + 0.3f; // catch a moving vehicle (tickEmpiresSprint)
				return true;
			}
			stopMoving();
			selectStickyForApproach();
			m_buildingAttack.mode = 1;
			m_buildingAttack.until = now + 3.0f;
			m_buildingAttack.readyAt = now + 0.25f;
			m_buildingAttack.pressUntil = 0.0f;
			m_buildingAttack.thrown = false;
			RCBOT_DIAG("[RCBOT2] scout-stun armed userid=%d target=%d dist=%.0f\n", userId,
				engine->IndexOfEdict(target), dist);
			return true;
		}
		if (m_buildingAttack.mode == 1)
		{
			const bool seismic = m_seismic.active;
			const bool seismicRunning = seismic && m_seismic.running &&
				!m_buildingAttack.thrown && m_buildingAttack.pressUntil <= 0.0f;
			if (!seismicRunning)
				stopMoving();
			Vector aimPoint = targetCenter;
			aimPoint.z += (std::min)(120.0f, dist * 0.25f);
			if (seismic)
			{
				// Ballistic view pitch from armEmpiresSeismicThrow (bot_empires_seismic.cpp).
				const Vector eye = getEyePosition();
				const float yaw = std::atan2(m_seismic.trackTargetAt.y - eye.y, m_seismic.trackTargetAt.x - eye.x);
				const float pitchRad = m_seismic.pitch * 3.14159265f / 180.0f;
				aimPoint = eye + Vector(std::cos(yaw) * std::cos(pitchRad), std::sin(yaw) * std::cos(pitchRad),
					-std::sin(pitchRad)) * 200.0f;
			}
			setLookAtTask(LOOK_VECTOR, 0.25f);
			setLookVector(aimPoint);
			if (now < m_buildingAttack.readyAt)
			{
				if (seismicRunning)
					stopMoving();
				return true;
			}
			if (seismic)
			{
				if (!m_pSchedules->isEmpty() || m_navigationIntent.active)
				{
					cancelNavigationAttempt("seismic-throw");
					m_pSchedules->freeMemory();
				}
				if (!seismicRunning)
					holdEmpiresHealPosition();
			}
			if (seismic && !m_buildingAttack.thrown && m_buildingAttack.pressUntil <= 0.0f)
			{
				QAngle want;
				VectorAngles(aimPoint - getEyePosition(), want);
				float dPitch = std::fabs(AngleNormalize(want.x) - AngleNormalize(m_vViewAngles.x));
				float dYaw = std::fabs(AngleNormalize(want.y - m_vViewAngles.y));
				if (seismicRunning)
				{
					// Running throw (5.31.1): sprint toward the target until forward velocity reaches
					// kRunReleaseMinSpeed, then release so the added speed carries the grenade past
					// an MG turret's 2000-HU range; stop immediately after pressing attack.
					setMoveTo(m_seismic.trackTargetAt);
					Vector dir2d(m_seismic.trackTargetAt.x - getOrigin().x,
						m_seismic.trackTargetAt.y - getOrigin().y, 0.0f);
					const float dirLen = dir2d.Length2D();
					Vector vel(0, 0, 0);
					float fwdSpeed = 0.0f;
					if (dirLen > 1.0f && CClassInterface::getVelocity(m_pEdict, &vel))
						fwdSpeed = (vel.x * dir2d.x + vel.y * dir2d.y) / dirLen;
					const bool runTimeout = (now - m_buildingAttack.readyAt) > 1.25f;
					if (dPitch > 3.5f || dYaw > 6.0f ||
						(!runTimeout && fwdSpeed < EmpiresSeismic::kRunReleaseMinSpeed))
						return true;
				}
				else
				{
					// ThrowGrenade adds the player's velocity: throw only once standing.
					Vector vel(0, 0, 0);
					if (CClassInterface::getVelocity(m_pEdict, &vel) && vel.Length2D() > 30.0f)
						return true;
					if (dPitch > 2.0f || dYaw > 3.0f)
						return true;
				}
			}
			if (!m_buildingAttack.thrown)
			{
				// Press only with the grenade in hand: the 0.75 s after selectWeaponName were not
				// always enough, the press then went to the rifle (Palmbay 170243: 2x thrown, ammo 3
				// and refinery health 150 unchanged).
				if (m_buildingAttack.pressUntil <= 0.0f)
				{
					const edict_t* active = CClassInterface::getCurrentWeapon(m_pEdict);
					const char* activeClass = active != nullptr && !active->IsFree() ? active->GetClassName() : nullptr;
					auto containsCi = [](const char* haystack, const char* needle) -> bool {
						if (haystack == nullptr || needle == nullptr || *needle == '\0')
							return false;
						for (const char* p = haystack; *p != '\0'; ++p)
						{
							const char* h = p;
							const char* n = needle;
							while (*h != '\0' && *n != '\0' &&
								std::tolower(static_cast<unsigned char>(*h)) ==
									std::tolower(static_cast<unsigned char>(*n)))
							{
								++h;
								++n;
							}
							if (*n == '\0')
								return true;
						}
						return false;
					};
					int cls = -1;
					bool clsDesired = false;
					bool clsKnown = false;
					const char* clsProp = nullptr;
					const bool scout = readEmpiresClass(m_pEdict, cls, clsDesired, clsKnown, clsProp) &&
						cls == EMP_CLASS_SCOUT;
					const bool rightSticky = seismic ? containsCi(activeClass, "seismic") :
						(containsCi(activeClass, "sticky") && (scout == containsCi(activeClass, "stun")));
					if (!rightSticky)
					{
						const bool be = getTeam() == EMP_TEAM_BE;
						const char* wanted = seismic ?
							(be ? "weapon_emp_imp_seismic_grenade" : "weapon_emp_nf_seismic_grenade") : scout ?
							(be ? "weapon_emp_imp_sticky_stun_grenade" : "weapon_emp_nf_sticky_Stun_grenade") :
							(be ? "weapon_emp_imp_sticky_grenade" : "weapon_emp_nf_sticky_grenade");
						if (const CBaseHandle* weapons = seismic ? nullptr : CClassInterface::getWeaponList(m_pEdict))
						{
							for (int slot = 0; slot < MAX_WEAPONS; ++slot)
							{
								edict_t* weapon = EmpiresCarriedWeapon(weapons[slot]);
								if (weapon == nullptr)
									continue;
								const char* wc = weapon->GetClassName();
								if (containsCi(wc, "sticky") && (scout == containsCi(wc, "stun")))
								{
									wanted = wc;
									break;
								}
							}
						}
						selectWeaponName(wanted);
						if (now >= m_killSpawn.nextBlockLog)
						{
							m_killSpawn.nextBlockLog = now + 1.0f;
							RCBOT_DIAG("[RCBOT2] building-sticky wait-weapon userid=%d active=%s\n", userId,
								activeClass != nullptr ? activeClass : "-");
						}
						return true;
					}
					m_buildingAttack.pressUntil = now + 0.45f;
				}
				if (now < m_buildingAttack.pressUntil)
				{
					if (m_pButtons != nullptr)
						m_pButtons->holdButton(IN_ATTACK, 0.2f);
					m_iButtons |= IN_ATTACK;
					return true;
				}
				if (m_pButtons != nullptr)
					m_pButtons->letGo(IN_ATTACK);
				m_iButtons &= ~IN_ATTACK;
				m_buildingAttack.thrown = true;
				m_buildingAttack.readyAt = now + 0.6f;
				if (seismic && m_seismic.trackStart > 0.0f)
				{
					RCBOT_DIAG("[RCBOT2] seismic thrown userid=%d target=%d class=%s dist=%.0f health=%d untracked\n",
						userId, engine->IndexOfEdict(target), targetClass, dist, health);
					return true;
				}
				if (seismic)
				{
					m_seismic.trackTarget = engine->IndexOfEdict(target);
					m_seismic.trackHealth = health;
					m_seismic.trackProjectile = 0;
					m_seismic.trackStart = now;
					m_seismic.trackResultAt = 0.0f;
					RCBOT_DIAG("[RCBOT2] seismic thrown userid=%d target=%d class=%s dist=%.0f health=%d view_pitch=%.1f view_yaw=%.1f "
						"eye=(%.0f %.0f %.0f)\n", userId, m_seismic.trackTarget, targetClass, dist, health,
						AngleNormalize(m_vViewAngles.x), AngleNormalize(m_vViewAngles.y), getEyePosition().x,
						getEyePosition().y, getEyePosition().z);
					return true;
				}
				RCBOT_DIAG("[RCBOT2] building-sticky thrown userid=%d target=%d class=%s dist=%.0f health=%d\n",
					userId, engine->IndexOfEdict(target), targetClass, dist, health);
				if (isVehicleTarget && m_grenadeVehicle.hitAt <= 0.0f && EmpiresVehicleDamageTotal(target, m_grenadeVehicle.hpBefore))
				{
					m_grenadeVehicle.hit = target;
					m_grenadeVehicle.hitAt = now + 7.5f;
				}
				const edict_t* thrownWep = CClassInterface::getCurrentWeapon(m_pEdict);
				const char* thrownCls = thrownWep != nullptr && !thrownWep->IsFree() ? thrownWep->GetClassName() : nullptr;
				bool isStunWep = false;
				if (thrownCls != nullptr)
					for (const char* p = thrownCls; *p != '\0' && !isStunWep; ++p)
						isStunWep = std::tolower(static_cast<unsigned char>(p[0])) == 's' &&
							p[1] != '\0' && std::tolower(static_cast<unsigned char>(p[1])) == 't' &&
							p[2] != '\0' && std::tolower(static_cast<unsigned char>(p[2])) == 'u' &&
							p[3] != '\0' && std::tolower(static_cast<unsigned char>(p[3])) == 'n';
				if (isStunWep && isVehicleTarget)
					EmpiresLawlietNoteStunThrown(getTeam(), engine->IndexOfEdict(target), dist);
				return true;
			}
			m_buildingAttack.target = nullptr;
			m_buildingAttack.mode = 0;
			m_buildingAttack.until = 0.0f;
			m_buildingAttack.next = now + (seismic ? 1.0f : 0.8f);
			m_seismic.holdUntil = seismic ? now + 1.2f : 0.0f;
			m_seismic.active = false;
			m_seismic.running = false;
			m_grenadeVehicle.active = false;
			if (!seismic)
				holsterEmpiresGrenadeIfHeld("thrown");
			return false;
		}
		if (m_buildingAttack.mode == 2)
		{
			bool sabotaged = false;
			if (readEmpiresEntityBoolProperty(target, "m_bSabotaged", sabotaged) && sabotaged)
			{
				if (m_pButtons != nullptr)
					m_pButtons->letGo(IN_USE);
				m_iButtons &= ~IN_USE;
				RCBOT_DIAG("[RCBOT2] building-sabotage done userid=%d target=%d class=%s dist=%.0f\n",
					userId, engine->IndexOfEdict(target), targetClass, dist);
				m_buildingAttack.target = nullptr;
				m_buildingAttack.mode = 0;
				m_buildingAttack.until = 0.0f;
				m_buildingAttack.next = now + 2.0f;
				return false;
			}
			stopMoving();
			setLookAtTask(LOOK_VECTOR, 0.25f);
			setLookVector(targetCenter);
			if (m_pButtons != nullptr)
				m_pButtons->holdButton(IN_USE, 0.25f);
			m_iButtons |= IN_USE;
			return true;
		}
	}

	if (now < m_buildingAttack.next)
	{
		// Engineer between two seismic throws: stay put for the next one.
		if (now < m_seismic.holdUntil)
		{
			// The navmesh follower rewrites the move target every frame: release the route.
			if (!m_pSchedules->isEmpty() || m_navigationIntent.active)
			{
				cancelNavigationAttempt("seismic-hold");
				m_pSchedules->freeMemory();
			}
			holdEmpiresHealPosition();
			return true;
		}
		// Between rapid follow-up shots on a building/CV, hold position instead of
		// letting goal-roam walk away for half a second.
		if (!m_turretAttack.rocketIsThreat && m_turretAttack.rocketTarget.get() != nullptr &&
			(m_buildingAttack.next - now) <= 1.0f)
		{
			stopMoving();
			return true;
		}
		return false;
	}
	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classProperty = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classProperty) ||
		(classId != EMP_CLASS_GRENADIER && classId != EMP_CLASS_RIFLEMAN && classId != EMP_CLASS_SCOUT &&
			classId != EMP_CLASS_ENGINEER))
		return false;
	if (classId == EMP_CLASS_ENGINEER)
		return armEmpiresSeismicThrow(now, userId, team);

	const int enemyTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
	const char* enemyCvClass = enemyTeam == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
	const Vector origin = getOrigin();
	const Vector eye = getEyePosition();

	// Rifleman sticky grenade attack on close enemy vehicles and the enemy CV (not buildings, user 27.11.).
	// handleEmpiresGrenadeVehicle chooses vehicle targets for both grenade classes.
	const bool vehicleGrenadesElsewhere = rcbot_empires_infantry_vehicle_grenades.GetBool();
	if (classId == EMP_CLASS_RIFLEMAN && vehicleGrenadesElsewhere)
		return false;
	if (classId == EMP_CLASS_RIFLEMAN)
	{
		const char* stickyName = team == EMP_TEAM_BE ? "weapon_emp_imp_sticky_grenade" : "weapon_emp_nf_sticky_grenade";
		edict_t* stickyWeapon = nullptr;
		int stickyAmmoType = -1;
		if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
		{
			for (int slot = 0; slot < MAX_WEAPONS; ++slot)
			{
				edict_t* weapon = EmpiresCarriedWeapon(weapons[slot]);
				if (weapon != nullptr && std::strcmp(weapon->GetClassName(), stickyName) == 0)
				{
					stickyWeapon = weapon;
					int secondary = -1;
					CClassInterface::getAmmoTypes(stickyWeapon, &stickyAmmoType, &secondary);
					break;
				}
			}
		}
		if (stickyWeapon == nullptr || stickyAmmoType < 0 || getAmmo(stickyAmmoType) <= 0)
		{
			m_buildingAttack.next = now + 2.0f;
			return false;
		}
		edict_t* best = nullptr;
		const char* bestClass = nullptr;
		float bestDist = 420.0f;
		float bestScore = 1.0e9f;
		int bestHealth = 0;
		bool bestIsApc = false;
		int bestChassis = -1;
		for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
		{
			edict_t* e = INDEXENT(index);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr || e->GetUnknown() == nullptr)
				continue;
			const char* className = e->GetClassName();
			const bool isCv = std::strcmp(className, enemyCvClass) == 0;
			bool isEnemyVehicle = false;
			bool isApc = false;
			int chassis = -1;
			if (!isCv && std::strcmp(className, "emp_vehicle") == 0)
			{
				int vTeam = -1;
				if (readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) && vTeam == enemyTeam &&
					EmpiresVehicleAlive(this, e))
				{
					isEnemyVehicle = true;
					readEmpiresEntityIntProperty(e, "m_iChassis", chassis);
					isApc = (chassis == 1 || chassis == 9);
				}
			}
			// Stickies only on vehicles and the enemy CV, never on buildings (user 27.11.).
			if (!isCv && !isEnemyVehicle)
				continue;
			const int health = 0;
			if (!EmpiresVehicleAlive(this, e))
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			const float dist = empiresNavGoalDistance2D(origin, at);
			if (dist >= 420.0f)
				continue;
			const float score = dist - (isApc ? 1000.0f : (isEnemyVehicle ? 200.0f : 0.0f));
			if (score >= bestScore)
				continue;
			QAngle aim;
			if (!empiresTurretRocketAim(eye, m_pEdict, e, aim, true))
				continue;
			best = e;
			bestClass = className;
			bestDist = dist;
			bestScore = score;
			bestHealth = health;
			bestIsApc = isApc;
			bestChassis = chassis;
		}
		if (best != nullptr)
		{
			releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::OBJECTIVE_ATTACK, "building-sticky");
			cancelNavigationAttempt("building-sticky");
			m_pSchedules->freeMemory();
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "building-sticky", 0.0f);
			stopMoving();
			m_buildingAttack.target = best;
			m_buildingAttack.mode = 1;
			m_buildingAttack.until = now + 4.0f;
			m_buildingAttack.readyAt = now + 0.75f;
			m_buildingAttack.pressUntil = 0.0f;
			m_buildingAttack.thrown = false;
			selectWeaponName(stickyName);
			if (bestIsApc)
				RCBOT_DIAG("[RCBOT2] anti-apc-priority who=rifleman-sticky userid=%d apc=%d chassis=%d dist=%.0f\n",
					userId, engine->IndexOfEdict(best), bestChassis, bestDist);
			RCBOT_DIAG("[RCBOT2] building-sticky armed userid=%d target=%d class=%s dist=%.0f health=%d ammo=%d\n",
				userId, engine->IndexOfEdict(best), bestClass, bestDist, bestHealth, getAmmo(stickyAmmoType));
			return true;
		}
		m_buildingAttack.next = now + 1.0f;
		return false;
	}

	// Scout sabotage on close unsabotaged enemy buildings (CEmpBuilding::Use 0x61e438).
	if (classId == EMP_CLASS_SCOUT)
	{
		// Sticky stun grenade on a close enemy vehicle first (TODO 3.22): Detonate 0x3e2770 calls
		// DisableVehicle(10) on an enemy vehicle it sticks to, no weapons for 10 s (vehicle-driving.md 7).
		// Thrown with the Rifleman sticky action (mode 1). NF class name is "..._sticky_Stun_grenade".
		const char* stunName = team == EMP_TEAM_BE ? "weapon_emp_imp_sticky_stun_grenade" : "weapon_emp_nf_sticky_stun_grenade";
		edict_t* stunWeapon = nullptr;
		int stunAmmoType = -1;
		if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
		{
			for (int slot = 0; slot < MAX_WEAPONS && stunWeapon == nullptr; ++slot)
			{
				edict_t* weapon = EmpiresCarriedWeapon(weapons[slot]);
				if (weapon == nullptr)
					continue;
				const char* wc = weapon->GetClassName();
				bool same = std::strlen(wc) == std::strlen(stunName);
				for (size_t c = 0; same && wc[c] != '\0'; ++c)
					same = std::tolower(static_cast<unsigned char>(wc[c])) == stunName[c];
				if (!same)
					continue;
				stunWeapon = weapon;
				stunName = wc; // the game's spelling for weapon selection
				int secondary = -1;
				CClassInterface::getAmmoTypes(stunWeapon, &stunAmmoType, &secondary);
			}
		}
		const bool stunReady = !vehicleGrenadesElsewhere && stunWeapon != nullptr && stunAmmoType >= 0 && getAmmo(stunAmmoType) > 0;
		{
			edict_t* bestVehicle = nullptr;
			float bestVehicleDist = kScoutStunApproach;
			float nearestSeen = 1.0e9f, nearestAny = 1.0e9f;
			for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
			{
				edict_t* e = INDEXENT(index);
				if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr || e->GetUnknown() == nullptr)
					continue;
				const char* eClass = e->GetClassName();
				const bool isVeh = std::strcmp(eClass, "emp_vehicle") == 0;
				const bool isNfCv = std::strcmp(eClass, "emp_nf_commander") == 0;
				const bool isImpCv = std::strcmp(eClass, "emp_imp_commander") == 0;
				if (!isVeh && !isNfCv && !isImpCv)
					continue;
				int vTeam = -1;
				if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) ||
					(vTeam != EMP_TEAM_NF && vTeam != EMP_TEAM_BE))
					vTeam = isNfCv ? EMP_TEAM_NF : (isImpCv ? EMP_TEAM_BE : -1);
				if (vTeam != enemyTeam || !EmpiresVehicleAlive(this, e))
					continue;
				const float dist = empiresNavGoalDistance2D(origin, CBotGlobals::entityOrigin(e));
				nearestAny = (std::min)(nearestAny, dist);
				QAngle aim;
				if (dist >= 1500.0f || !empiresTurretRocketAim(eye, m_pEdict, e, aim, true))
					continue;
				nearestSeen = (std::min)(nearestSeen, dist);
				if (dist >= bestVehicleDist || ScoutStunTargetTooFast(e, dist))
					continue;
				bestVehicle = e;
				bestVehicleDist = dist;
			}
			// Why a scout near an enemy vehicle does not go for it (every 10 s at most).
			if (!vehicleGrenadesElsewhere && (bestVehicle == nullptr || !stunReady) && nearestAny < 1500.0f && now >= m_killSpawn.nextBlockLog)
			{
				m_killSpawn.nextBlockLog = now + 10.0f;
				RCBOT_DIAG("[RCBOT2] scout-stun skip userid=%d reason=%s nearest=%.0f seen=%.0f\n", userId,
					stunWeapon == nullptr ? "no-weapon" : (!stunReady ? "no-ammo" :
					(nearestSeen < kScoutStunApproach ? "moving" : (nearestSeen < 1.0e9f ? "far" : "no-sight"))), nearestAny, nearestSeen < 1.0e9f ? nearestSeen : -1.0f);
			}
			if (bestVehicle != nullptr && stunReady)
			{
				releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::OBJECTIVE_ATTACK, "scout-stun");
				cancelNavigationAttempt("scout-stun");
				m_pSchedules->freeMemory();
				if (m_navGoal.active)
					endEmpiresNavmeshGoal("drop", "scout-stun", 0.0f);
				// Walk up with the grenade out (mode 3), throw from <= kScoutStunThrow (mode 1).
				m_buildingAttack.target = bestVehicle;
				m_buildingAttack.mode = 3;
				m_buildingAttack.until = now + 8.0f;
				m_buildingAttack.pressUntil = 0.0f;
				m_buildingAttack.thrown = false;
				selectWeaponName(stunName);
				RCBOT_DIAG("[RCBOT2] scout-stun approach userid=%d target=%d dist=%.0f ammo=%d\n",
					userId, engine->IndexOfEdict(bestVehicle), bestVehicleDist, getAmmo(stunAmmoType));
				return true;
			}
		}
		edict_t* best = nullptr;
		const char* bestClass = nullptr;
		float bestDist = 260.0f;
		for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
		{
			edict_t* e = INDEXENT(index);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr || e->GetUnknown() == nullptr)
				continue;
			const char* className = e->GetClassName();
			if (std::strncmp(className, "emp_building_", 13) != 0 ||
				std::strstr(className, "physbox") != nullptr ||
				std::strstr(className, "panel") != nullptr ||
				std::strstr(className, "wall") != nullptr)
				continue;
			int buildingTeam = -1;
			if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", buildingTeam) ||
				(buildingTeam != EMP_TEAM_NF && buildingTeam != EMP_TEAM_BE))
			{
				buildingTeam = std::strncmp(className, "emp_building_nf_", 16) == 0 ? EMP_TEAM_NF :
					(std::strncmp(className, "emp_building_imp_", 17) == 0 ? EMP_TEAM_BE : -1);
			}
			if (buildingTeam != enemyTeam)
				continue;
			int health = 0;
			if (!readEmpiresEntityIntProperty(e, "m_iHealth", health) || health <= 0)
				continue;
			// CEmpBuilding::CanBeSabotaged (server_srv.so 0x613360) checks m_bFullyBuilt (+0x492) and
			// !m_bSabotaged (+0x5c0); unbuilt buildings ignore +use sabotage completely (canyon 20261128-222418).
			bool fullyBuilt = true;
			if (readEmpiresEntityBoolProperty(e, "m_bFullyBuilt", fullyBuilt) && !fullyBuilt)
				continue;
			bool sabotaged = false;
			if (readEmpiresEntityBoolProperty(e, "m_bSabotaged", sabotaged) && sabotaged)
				continue;
			bool canSabotage = true;
			if (readEmpiresEntityBoolProperty(e, "m_bCanBeSabotaged", canSabotage) && !canSabotage)
				continue;
			if (index == m_buildingAttack.sabotageSkipEntity && now < m_buildingAttack.sabotageSkipUntil)
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			const float dist = empiresNavGoalDistance2D(origin, at);
			// Compute distance to building hull (large buildings like VF/barracks have ~160 HU half-extents).
			float hullDist = dist;
			if (ICollideable* col = e->GetCollideable())
			{
				const Vector mins = col->OBBMins();
				const Vector maxs = col->OBBMaxs();
				const float radius = (std::max)(maxs.x - mins.x, maxs.y - mins.y) * 0.5f;
				hullDist = (std::max)(0.0f, dist - radius);
			}
			if (hullDist > 110.0f || dist >= bestDist)
				continue;
			best = e;
			bestClass = className;
			bestDist = dist;
		}
		if (best != nullptr)
		{
			releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::OBJECTIVE_ATTACK, "building-sabotage");
			cancelNavigationAttempt("building-sabotage");
			m_pSchedules->freeMemory();
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "building-sabotage", 0.0f);
			stopMoving();
			m_buildingAttack.target = best;
			m_buildingAttack.mode = 2;
			m_buildingAttack.until = now + 8.0f;
			m_buildingAttack.readyAt = now;
			m_buildingAttack.pressUntil = 0.0f;
			m_buildingAttack.thrown = false;
			RCBOT_DIAG("[RCBOT2] building-sabotage start userid=%d target=%d class=%s dist=%.0f\n",
				userId, engine->IndexOfEdict(best), bestClass, bestDist);
			return true;
		}
		m_buildingAttack.next = now + 1.0f;
		return false;
	}

	// Locate RPG launcher and ammo once.
	const char* rpgName = team == EMP_TEAM_BE ? "weapon_emp_imp_rpg" : "weapon_emp_nf_rpg";
	edict_t* launcher = nullptr;
	int rpgAmmoType = -1;
	if (const CBaseHandle* weapons = CClassInterface::getWeaponList(m_pEdict))
	{
		for (int slot = 0; slot < MAX_WEAPONS; ++slot)
		{
			edict_t* weapon = EmpiresCarriedWeapon(weapons[slot]);
			if (weapon != nullptr && std::strcmp(weapon->GetClassName(), rpgName) == 0)
			{
				launcher = weapon;
				int secondary = -1;
				CClassInterface::getAmmoTypes(launcher, &rpgAmmoType, &secondary);
				break;
			}
		}
	}
	const bool hasRpgAmmo = launcher != nullptr && rpgAmmoType >= 0 && getAmmo(rpgAmmoType) > 0;

	int humanOrderType = 0;
	int humanOrderTargetEnt = 0;
	const bool hasHumanAttackTarget = hasActiveHumanCommanderOrder(&humanOrderType, &humanOrderTargetEnt) &&
		humanOrderType == EmpiresPriority::kOrderAttackTarget && humanOrderTargetEnt > 0;
	edict_t* breachWallEdict = (m_wallDeconstruct.breachWallUntil > now) ? m_wallDeconstruct.breachWall.get() : nullptr;

	struct TargetCandidate
	{
		edict_t* edict;
		const char* className;
		Vector origin;
		float dist;
		float score;
		int health;
		bool isCv;
		bool isApc;
		int chassis;
		bool priorityTarget;
	};
	std::vector<TargetCandidate> candidates;
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* e = INDEXENT(index);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr || e->GetUnknown() == nullptr)
			continue;
		const char* className = e->GetClassName();
		const bool isOrderedTarget = hasHumanAttackTarget && index == humanOrderTargetEnt;
		const bool isBreachWall = breachWallEdict != nullptr && e == breachWallEdict;
		const bool isCv = std::strcmp(className, enemyCvClass) == 0;
		bool isApc = false;
		bool isEnemyVehicle = false;
		int chassis = -1;
		if (!isCv && std::strcmp(className, "emp_vehicle") == 0)
		{
			int vTeam = -1;
			if (readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) && vTeam == enemyTeam &&
				EmpiresVehicleAlive(this, e))
			{
				isEnemyVehicle = true;
				if (readEmpiresEntityIntProperty(e, "m_iChassis", chassis) && (chassis == 1 || chassis == 9))
					isApc = true;
			}
		}
		bool isBuilding = false;
		if (!isCv && !isApc && !(isOrderedTarget && isEnemyVehicle))
		{
			const bool isEngWall = std::strcmp(className, "emp_eng_walls") == 0;
			const bool isEmpBuilding = std::strncmp(className, "emp_building_", 13) == 0 &&
				std::strstr(className, "physbox") == nullptr &&
				std::strstr(className, "panel") == nullptr;
			if (!isEmpBuilding && !(isEngWall && (isOrderedTarget || isBreachWall)))
				continue;
			int buildingTeam = -1;
			if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", buildingTeam) ||
				(buildingTeam != EMP_TEAM_NF && buildingTeam != EMP_TEAM_BE))
			{
				buildingTeam = std::strncmp(className, "emp_building_nf_", 16) == 0 ? EMP_TEAM_NF :
					(std::strncmp(className, "emp_building_imp_", 17) == 0 ? EMP_TEAM_BE : -1);
			}
			if (buildingTeam != enemyTeam)
				continue;
			isBuilding = true;
		}
		int health = 0;
		const bool isVehTarget = isCv || isApc || (isOrderedTarget && isEnemyVehicle);
		const bool hasHealth = !isVehTarget && readEmpiresEntityIntProperty(e, "m_iHealth", health);
		if (isVehTarget ? !EmpiresVehicleAlive(this, e) : (!hasHealth || health <= 0))
			continue;
		const Vector at = CBotGlobals::entityOrigin(e);
		const float dist = empiresNavGoalDistance2D(origin, at);
		const float minDist = (isOrderedTarget || isBreachWall) ? 350.0f : 220.0f;
		if (dist < minDist || dist > 4800.0f)
			continue;
		float bonus = 0.0f;
		if (isOrderedTarget)
			bonus = 4000.0f;
		else if (isBreachWall)
			bonus = 3000.0f;
		else if (isApc)
			bonus = 1500.0f;
		else if (isCv)
			bonus = 800.0f;
		else if (std::strstr(className, "barracks") != nullptr ||
			std::strstr(className, "vehiclefactory") != nullptr)
			bonus = 400.0f;
		else if (std::strstr(className, "refinery") != nullptr ||
			std::strstr(className, "radar") != nullptr ||
			std::strstr(className, "turret") != nullptr)
			bonus = 200.0f;
		candidates.push_back({ e, className, at, dist, dist - bonus, health, isCv, isApc, chassis,
			isOrderedTarget || isBreachWall });
	}
	if (!candidates.empty())
		std::sort(candidates.begin(), candidates.end(),
			[](const TargetCandidate& a, const TargetCandidate& b) { return a.score < b.score; });

	// 1. RPG on direct line of sight (350..4800 HU for ordered/breach targets, else 220..4800 HU).
	if (hasRpgAmmo && !candidates.empty())
	{
		for (const TargetCandidate& c : candidates)
		{
			if (c.dist > 4800.0f || c.dist < (c.priorityTarget ? 350.0f : 220.0f))
				continue;
			QAngle aim;
			if (!empiresTurretRocketAim(eye, m_pEdict, c.edict, aim, true))
				continue;
			armEmpiresRocket(c.edict, launcher, rpgAmmoType, aim, c.health, rpgName);
			if (c.isApc)
				RCBOT_DIAG("[RCBOT2] anti-apc-priority who=grenadier-rpg userid=%d apc=%d chassis=%d dist=%.0f\n",
					userId, engine->IndexOfEdict(c.edict), c.chassis, c.dist);
			RCBOT_DIAG("[RCBOT2] building-rpg armed userid=%d target=%d class=%s dist=%.0f health=%d ammo=%d\n",
				userId, engine->IndexOfEdict(c.edict), c.className, c.dist, c.health, m_turretAttack.rocketAmmo);
			return true;
		}
	}

	// 1b. Close-range Mine breach for human Attack-Target or walled-off enemy wall when RPG is unavailable/too close.
	for (const TargetCandidate& c : candidates)
	{
		if (!c.priorityTarget || c.dist > 260.0f)
			continue;
		if (requestEmpiresMineFireOnce())
		{
			m_buildingAttack.next = now + 2.5f;
			RCBOT_DIAG("[RCBOT2] wall-breach mine userid=%d target=%d class=%s dist=%.0f\n",
				userId, engine->IndexOfEdict(c.edict), c.className, c.dist);
			return true;
		}
	}

	// 2. Mortar fallback when no RPG line or out of RPG ammo (only at ~1x timescale).
	if (gpGlobals->curtime - gpGlobals->realtime <= 25.0f)
	{
		auto apcSpottedByTeam = [&](const Vector& apcOrigin) {
			if (enginetrace == nullptr)
				return false;
			auto worldClear = [&](const Vector& from, const Vector& to) {
				trace_t hit;
				Ray_t ray;
				ray.Init(from, to);
				CTraceFilterWorldOnly worldOnly;
				// Visual spotting for indirect mortar fire (arcs over grates).
				enginetrace->TraceRay(ray, static_cast<int>(EmpiresFireLine::kMaskSight), &worldOnly, &hit);
				return hit.fraction > 0.97f;
			};
			const Vector centre(apcOrigin.x, apcOrigin.y, apcOrigin.z + 48.0f);
			if ((eye - centre).Length() < 3500.0f && worldClear(eye, centre))
				return true;
			for (int p = 1; p <= gpGlobals->maxClients; ++p)
			{
				edict_t* mate = engine->PEntityOfEntIndex(p);
				if (mate == nullptr || mate->IsFree() || mate == m_pEdict ||
					CClassInterface::getTeam(mate) != team || !CBotGlobals::entityIsAlive(mate))
					continue;
				const Vector mateEye = CBotGlobals::entityOrigin(mate) + Vector(0, 0, 64.0f);
				if ((mateEye - centre).Length() < 3500.0f && worldClear(mateEye, centre))
					return true;
			}
			return false;
		};
		for (const TargetCandidate& c : candidates)
		{
			if (c.dist < 600.0f || c.dist > 4800.0f)
				continue;
			// 3.20: no blind mortar. With fair intel only at a target on the team board (at the remembered
			// spot) or in the grenadier's own sight; without it an APC still needs a teammate's sight.
			Vector knownAt = c.origin;
			if (EmpiresFairIntelEnabled(team))
			{
				const Vector centre(c.origin.x, c.origin.y, c.origin.z + 48.0f);
				const bool ownSight = enginetrace != nullptr && (eye - centre).Length() < 3500.0f &&
					CBotGlobals::isVisible(eye, centre);
				if (ownSight)
					EmpiresTeamIntelReportSight(this, c.edict);
				else if (!EmpiresTeamIntelKnownPos(team, c.edict, knownAt))
				{
					if (now >= m_mortar.hiddenLogAt)
					{
						m_mortar.hiddenLogAt = now + 10.0f;
						RCBOT_DIAG("[RCBOT2] building-mortar skip userid=%d target=%d class=%s dist=%.0f reason=not-known\n",
							userId, engine->IndexOfEdict(c.edict), c.className, c.dist);
					}
					continue;
				}
			}
			else if (c.isApc && !apcSpottedByTeam(c.origin))
				continue;
			const Vector targetPoint(knownAt.x, knownAt.y, knownAt.z + 24.0f);
			QAngle angles;
			Vector launchOrigin, hitPoint;
			if (!findEmpiresMortarAim(origin + Vector(0, 0, 44), targetPoint, true, angles, launchOrigin, hitPoint))
				continue;
			cancelNavigationAttempt("building-mortar");
			m_pSchedules->freeMemory();
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "building-mortar", 0.0f);
			stopMoving();
			if (requestEmpiresMortarAtPointOnce(targetPoint, true))
			{
				m_buildingAttack.next = now + 2.0f;
				if (c.isApc)
					RCBOT_DIAG("[RCBOT2] anti-apc-priority who=grenadier-mortar userid=%d apc=%d chassis=%d dist=%.0f\n",
						userId, engine->IndexOfEdict(c.edict), c.chassis, c.dist);
				RCBOT_DIAG("[RCBOT2] building-mortar fire userid=%d target=%d class=%s dist=%.0f health=%d\n",
					userId, engine->IndexOfEdict(c.edict), c.className, c.dist, c.health);
				return true;
			}
			break;
		}
		// 2b. Grenadier mortar against clustered or mid-range enemy infantry (1x timescale only).
		const bool closeInfantryThreat = m_pEnemy.get() != nullptr &&
			hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && distanceFrom(m_pEnemy.get()) < 650.0f;
		if (!closeInfantryThreat && playerinfomanager != nullptr)
		{
			struct EnemyInf { Vector pos; float dist; };
			std::vector<EnemyInf> enemyInfs;
			for (int p = 1; p <= gpGlobals->maxClients; ++p)
			{
				edict_t* ep = engine->PEntityOfEntIndex(p);
				IPlayerInfo* epi = ep != nullptr && !ep->IsFree() ? playerinfomanager->GetPlayerInfo(ep) : nullptr;
				if (epi == nullptr || !epi->IsConnected() || epi->IsDead() || epi->GetHealth() <= 0 ||
					epi->IsObserver() || epi->GetTeamIndex() != enemyTeam || EmpiresPlayerLifeStateDead(ep) ||
					EmpiresVehiclePlayerVehicle(this, ep) >= 0)
					continue;
				const Vector epos = CBotGlobals::entityOrigin(ep);
				const float d = empiresNavGoalDistance2D(origin, epos);
				if (d < 700.0f || d > 2600.0f)
					continue;
				if (!apcSpottedByTeam(epos))
					continue;
				enemyInfs.push_back({ epos, d });
			}
			Vector bestInfTarget = vec3_origin;
			int bestScore = 0;
			for (size_t a = 0; a < enemyInfs.size(); ++a)
			{
				int cluster = 1;
				for (size_t b = 0; b < enemyInfs.size(); ++b)
					if (a != b && empiresNavGoalDistance2D(enemyInfs[a].pos, enemyInfs[b].pos) <= 350.0f)
						++cluster;
				const int score = cluster >= 2 ? (cluster * 10) : (enemyInfs[a].dist >= 900.0f && enemyInfs[a].dist <= 2400.0f ? 5 : 0);
				if (score > bestScore)
				{
					bestScore = score;
					bestInfTarget = enemyInfs[a].pos;
				}
			}
			if (bestScore > 0)
			{
				const Vector targetPoint(bestInfTarget.x, bestInfTarget.y, bestInfTarget.z + 18.0f);
				QAngle angles;
				Vector launchOrigin, hitPoint;
				if (findEmpiresMortarAim(origin + Vector(0, 0, 44), targetPoint, true, angles, launchOrigin, hitPoint))
				{
					cancelNavigationAttempt("infantry-mortar");
					m_pSchedules->freeMemory();
					if (m_navGoal.active)
						endEmpiresNavmeshGoal("drop", "infantry-mortar", 0.0f);
					stopMoving();
					if (requestEmpiresMortarAtPointOnce(targetPoint, true))
					{
						m_buildingAttack.next = now + 2.2f;
						RCBOT_DIAG("[RCBOT2] infantry-mortar fire userid=%d score=%d dist=%.0f\n",
							userId, bestScore, empiresNavGoalDistance2D(origin, bestInfTarget));
						return true;
					}
				}
			}
		}
	}

	m_buildingAttack.next = now + 1.5f;
	return false;
}

bool CBotEmpires::handleEmpiresNavmeshGoal()
{
	if (m_pSchedules == nullptr || gpGlobals == nullptr || engine == nullptr ||
		m_pEdict == nullptr || m_pEdict->IsFree())
		return false;
	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	const float now = gpGlobals->curtime;

	// Holding a capture point: stay put until the hold ends.
	if (m_navGoal.holdUntil > now && m_pSchedules->isEmpty() && m_navGoal.defendHoldEntity > 0)
	{
		const CEmpiresMod* pHoldMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
		bool alarm = false;
		for (const CEmpiresMod::CapturePointObservation& point : pHoldMod->getCapturePoints())
			if (point.entityIndex == m_navGoal.defendHoldEntity)
			{
				alarm = empiresPointUnderAttack(point, team) &&
					empiresNavGoalDistance2D(getOrigin(), m_navGoal.defendHoldOrigin) > 200.0f;
				break;
			}
		if (alarm)
		{
			RCBOT_DIAG("[RCBOT2] goal-roam defend-hold-break userid=%d entity=%d reason=alarm\n",
				engine->GetPlayerUserId(m_pEdict), m_navGoal.defendHoldEntity);
			m_navGoal.holdUntil = 0.0f;
		}
		else
			handleEmpiresDefendMines(now);
	}
	if (EmpiresGoalRoam::KeepCaptureHoldAlive(m_navGoal.holdUntil > now, m_pSchedules->isEmpty(),
		m_navGoal.arrivedAtCapture, m_navGoal.captureHoldNudged))
	{
		if (m_navGoal.arrivedAtCapture)
		{
			const CEmpiresMod* pMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
			for (const CEmpiresMod::CapturePointObservation& point : pMod->getCapturePoints())
			{
				if (point.entityIndex != m_navGoal.entity)
					continue;
				if (point.teamOwnerKnown && point.teamOwner == team)
				{
					m_navGoal.arrivedAtCapture = false;
					m_navGoal.holdUntil = 0.0f;
					m_navGoal.captureHoldNudged = false;
					cancelNavigationAttempt("capture-completed");
					m_pSchedules->freeMemory();
					const std::string detail = "point=" +
						std::to_string(point.pointIndex) + ";navmesh-goal";
					EmpiresAnalysis::RecordBotEvent(this, "CAPTURE_COMPLETED",
						nullptr, detail.c_str());
					break;
				}
				const Vector anchor = point.groundApproachKnown ? point.groundApproachOrigin : point.origin;
				const float dist2D = empiresNavGoalDistance2D(getOrigin(), anchor);
				EmpiresGoalRoam::CaptureHoldTracker tr;
				tr.lastProgressAt = m_navGoal.captureHoldProgressAt;
				tr.lastProgress = m_navGoal.captureHoldProgress;
				tr.nudged = m_navGoal.captureHoldNudged;
				const EmpiresGoalRoam::CaptureHoldAction action = EmpiresGoalRoam::TickCaptureHoldProgress(
					tr, now, point.progressKnown, point.progress, dist2D);
				m_navGoal.captureHoldProgressAt = tr.lastProgressAt;
				m_navGoal.captureHoldProgress = tr.lastProgress;
				m_navGoal.captureHoldNudged = tr.nudged;
				if (action == EmpiresGoalRoam::CAPTURE_HOLD_NUDGE_CLOSER)
				{
					RCBOT_DIAG("[RCBOT2] stall-escalate who=capture-hold stage=1 reason=no-progress userid=%d entity=%d dist=%.0f progress=%d\n",
						engine->GetPlayerUserId(m_pEdict), point.entityIndex, dist2D, point.progress);
					if (!requestNavigation(anchor, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, point.entityIndex))
						setMoveTo(anchor);
					m_navGoal.holdUntil = (std::max)(m_navGoal.holdUntil, now + 10.0f);
				}
				else if (action == EmpiresGoalRoam::CAPTURE_HOLD_END_STALLED)
				{
					RCBOT_DIAG("[RCBOT2] stall-escalate who=capture-hold stage=2 reason=no-progress userid=%d entity=%d dist=%.0f progress=%d\n",
						engine->GetPlayerUserId(m_pEdict), point.entityIndex, dist2D, point.progress);
					m_navGoal.arrivedAtCapture = false;
					m_navGoal.holdUntil = 0.0f;
					m_navGoal.captureHoldNudged = false;
					cancelNavigationAttempt("capture-hold-stalled");
					m_pSchedules->freeMemory();
					endEmpiresNavmeshGoal("fail", "capture-hold-stalled", kNavGoalFailAvoid);
				}
				break;
			}
		}
		if (m_navGoal.holdUntil > now)
			return true;
	}
	m_navGoal.holdUntil = 0.0f;
	m_navGoal.arrivedAtCapture = false;
	m_navGoal.captureHoldNudged = false;
	m_navGoal.defendHoldEntity = -1;
	m_navGoal.defendMineAimUntil = 0.0f;

	// Boarded a vehicle with a running goal: end it without a failure penalty, a foot
	// route from the seat position would only fail.
	if (m_navGoal.active && EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
	{
		endEmpiresNavmeshGoal("drop", "in-vehicle", 0.0f);
		cancelNavigationAttempt("goal-roam-drop");
		m_pSchedules->freeMemory();
		return true;
	}

	if (m_navGoal.active)
	{
		// Target still valid?
		const char* dropReason = nullptr;
		edict_t* pTarget = m_navGoal.entity > 0 ?
			INDEXENT(m_navGoal.entity) : nullptr;
		if (pTarget == nullptr || pTarget->IsFree() ||
			pTarget->GetClassName() == nullptr ||
			std::strcmp(pTarget->GetClassName(), m_navGoal.cls) != 0)
		{
			dropReason = "entity-gone";
		}
		else if (m_navGoal.type == NAVGOAL_CAPTURE)
		{
			const CEmpiresMod* pMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
			for (const CEmpiresMod::CapturePointObservation& point : pMod->getCapturePoints())
			{
				if (point.entityIndex != m_navGoal.entity)
					continue;
				if (point.teamOwnerKnown && point.teamOwner == team)
					dropReason = "captured-by-team";
				break;
			}
		}
		else if (m_navGoal.type == NAVGOAL_DEFEND)
		{
			const CEmpiresMod* pMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
			for (const CEmpiresMod::CapturePointObservation& point : pMod->getCapturePoints())
			{
				if (point.entityIndex != m_navGoal.entity)
					continue;
				if (EmpiresGoalRoam::DefendPointLost(point.teamOwnerKnown, point.teamOwner, team))
					dropReason = "point-lost";
				else if (empiresPointUnderAttack(point, team) &&
					empiresNavGoalDistance2D(m_navGoal.origin,
						point.groundApproachKnown ? point.groundApproachOrigin : point.origin) > 200.0f)
					dropReason = "alarm";
				break;
			}
		}
		else if (m_navGoal.type == NAVGOAL_BUILDING)
		{
			int buildingTeam = -1, health = 0;
			if ((readEmpiresEntityIntProperty(pTarget, "m_iTeamNum", buildingTeam) &&
				buildingTeam == team) ||
				!readEmpiresEntityIntProperty(pTarget, "m_iHealth", health) || health <= 0)
				dropReason = "building-gone-or-friendly";
		}
		else if (m_navGoal.type == NAVGOAL_COMMANDER)
		{
			if (!EmpiresVehicleAlive(this, pTarget))
				dropReason = "commander-dead";
		}
		else if (m_navGoal.type == NAVGOAL_REPAIR)
		{
			int health = 0, maxHealth = 0;
			if (!readEmpiresEntityIntProperty(pTarget, "m_iHealth", health) ||
				!readEmpiresEntityIntProperty(pTarget, "m_iMaxHealth", maxHealth) ||
				health <= 0 || health >= maxHealth)
				dropReason = "repaired";
		}

		// Re-route an active roam goal when the Team Director assigns this bot/squad to a
		// different valid flank target (e.g. bot picked center flag at t=1 s before squads
		// split onto Flank A/B at t=2 s, or its flank's refinery was built so the squad advances).
		if (dropReason == nullptr && m_commanderMove.orderType == 0 && !hasActiveHumanCommanderOrder())
		{
			const int selfClient = engine->IndexOfEdict(m_pEdict);
			const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
			const EmpiresTeamDirector::Goal* dirGoal = board != nullptr ?
				EmpiresTeamDirector::GoalForRoam(*board, selfClient) : nullptr;
			const bool isRepairOrDefend = m_navGoal.type == NAVGOAL_REPAIR || m_navGoal.type == NAVGOAL_DEFEND;
			if (!isRepairOrDefend && dirGoal != nullptr && dirGoal->entity > 0 &&
				dirGoal->entity != m_navGoal.entity &&
				(now - m_navGoal.start) >= EmpiresGoalRoam::kDirectorReassignMinAge)
			{
				const Vector curOrigin = getOrigin();
				const float curDist = empiresNavGoalDistance2D(curOrigin, m_navGoal.origin);
				if (curDist >= EmpiresGoalRoam::kDirectorReassignKeepNearDist)
				{
					const unsigned curBlockGen = RCBotNavMesh::BlockGeneration();
					bool dirAvoided = false;
					for (const EmpiresNavGoalAvoid& slot : m_navGoal.avoid)
					{
						if (slot.entity == dirGoal->entity && EmpiresGoalRoam::NoPathAvoidStillActive(
							now, slot.until, slot.resetOnBlockGen, slot.blockGen, curBlockGen))
						{
							dirAvoided = true;
							break;
						}
					}
					bool dirValid = false;
					edict_t* dirEdict = !dirAvoided ? INDEXENT(dirGoal->entity) : nullptr;
					const char* dirCls = dirEdict != nullptr && !dirEdict->IsFree() ? dirEdict->GetClassName() : nullptr;
					const Vector dirPos(dirGoal->pos[0], dirGoal->pos[1], dirGoal->pos[2]);
					if (dirCls != nullptr && !isInsideEmpiresTurretThreat(dirPos) &&
						(!RCBotNavMesh::IsLoaded() || RCBotNavMesh::CanReachComponent(curOrigin, dirPos)))
					{
						if (std::strcmp(dirCls, "emp_resource_point") == 0)
						{
							const Vector resOrg = CBotGlobals::entityOrigin(dirEdict);
							bool hasOwnRef = false;
							for (int idx = gpGlobals->maxClients + 1; idx < gpGlobals->maxEntities; ++idx)
							{
								edict_t* re = INDEXENT(idx);
								const char* rcls = re != nullptr && !re->IsFree() ? re->GetClassName() : nullptr;
								if (rcls == nullptr || std::strstr(rcls, "refinery") == nullptr ||
									std::strstr(rcls, "physbox") != nullptr || std::strstr(rcls, "panel") != nullptr)
									continue;
								int rTeam = -1;
								if (!readEmpiresEntityIntProperty(re, "m_iTeamNum", rTeam) || rTeam != team)
									continue;
								if (empiresNavGoalDistance2D(CBotGlobals::entityOrigin(re), resOrg) < 300.0f)
								{
									hasOwnRef = true;
									break;
								}
							}
							dirValid = !hasOwnRef;
						}
						else if (std::strcmp(dirCls, "emp_cap_point") == 0)
						{
							if (!EmpiresTeamDirectorIsFlagNoPath(team, dirGoal->entity, curBlockGen))
							{
								const CEmpiresMod* pMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
								for (const CEmpiresMod::CapturePointObservation& pt : pMod->getCapturePoints())
								{
									if (pt.entityIndex != dirGoal->entity)
										continue;
									const bool capKnown = team == EMP_TEAM_NF ? pt.nfCappableKnown : pt.beCappableKnown;
									const int capVal = team == EMP_TEAM_NF ? pt.nfCappable : pt.beCappable;
									dirValid = (!capKnown || capVal != 0) &&
										!(pt.teamOwnerKnown && pt.teamOwner == team) &&
										EmpiresCapturePointOnMesh(pt);
									break;
								}
							}
						}
						else if (EmpiresTeamIntelKnows(team, dirEdict))
						{
							int bTeam = -1, bHp = 0;
							if (std::strncmp(dirCls, "emp_building_", 13) == 0 &&
								readEmpiresEntityIntProperty(dirEdict, "m_iTeamNum", bTeam) && bTeam != team &&
								readEmpiresEntityIntProperty(dirEdict, "m_iHealth", bHp) && bHp > 0)
								dirValid = true;
							else if ((std::strcmp(dirCls, "emp_imp_commander") == 0 ||
								std::strcmp(dirCls, "emp_nf_commander") == 0) &&
								EmpiresVehicleAlive(this, dirEdict))
								dirValid = true;
						}
					}
					if (EmpiresGoalRoam::ShouldReassignToDirectorGoal(
						isRepairOrDefend, m_navGoal.entity, now - m_navGoal.start, curDist,
						dirGoal->entity, dirValid))
					{
						dropReason = "director-reassigned";
					}
				}
			}
		}

		if (dropReason != nullptr)
		{
			// Dropped right after the pick: the target was never valid; wait before the next pick so no
			// drop reason can loop every think (palmbay 20261128-145417, bot_empires_goal_roam.h).
			const float sincePick = now - m_navGoal.start;
			const float wait = EmpiresGoalRoam::QuickDropDelay(sincePick, m_navGoal.quickDrops);
			endEmpiresNavmeshGoal("drop", dropReason, 0.0f);
			cancelNavigationAttempt("goal-roam-drop");
			m_pSchedules->freeMemory();
			if (wait > 0.0f)
			{
				m_navGoal.nextPick = now + wait;
				RCBOT_DIAG("[RCBOT2] goal-roam quick-drop userid=%d reason=%s since_pick=%.1f wait=%.0f streak=%d\n",
					engine->GetPlayerUserId(m_pEdict), dropReason, sincePick, wait, m_navGoal.quickDrops);
			}
			return true;
		}

		const Vector origin = getOrigin();
		const float dist = empiresNavGoalDistance2D(origin, m_navGoal.origin);
		const bool defendPatrol = m_navGoal.type == NAVGOAL_DEFEND && rcbot_empires_defend_patrol.GetBool();
		const float radius = defendPatrol ? kNavGoalDefendPatrolRadius : empiresNavGoalArriveRadius(m_navGoal.type);
		// Swimming 125 under a boat deck counted as arrived; the bot held there and drowned
		// (emp_palmbay cp_boat, run 20261122-050235-...-p49931).
		const bool closeInHeight = std::fabs(origin.z - m_navGoal.origin.z) < 150.0f &&
			!(CClassInterface::getWaterLevel(m_pEdict) >= 1 && m_navGoal.origin.z - origin.z > 64.0f);
		const bool drained = m_pSchedules->isEmpty();
		// Repair needs the building's floor: the kit reaches 100 (as_escort: a route
		// that ended one storey above turret 292 counted as arrived).
		const bool repair = m_navGoal.type == NAVGOAL_REPAIR;
		// Flags too: a route that ended on the sea floor 312 under the boat deck (palmbay cp_boat)
		// counted as arrived and the bot held there until it drowned (reverse-engineering/notes/maps.md).
		const bool needHeight = repair || m_navGoal.type == NAVGOAL_CAPTURE ||
			m_navGoal.type == NAVGOAL_DEFEND;
		if ((dist <= radius && closeInHeight) || (drained && dist <= radius * 2.0f && (!needHeight || closeInHeight)))
		{
			const bool capture = m_navGoal.type == NAVGOAL_CAPTURE;
			const bool defend = m_navGoal.type == NAVGOAL_DEFEND;
			const int heldEntity = m_navGoal.entity;
			endEmpiresNavmeshGoal("arrive", drained ? "route-complete" : "in-radius",
				capture || defend ? 0.0f : kNavGoalArrivedAvoid);
			if (defend)
			{
				cancelNavigationAttempt("goal-roam-arrive");
				m_pSchedules->freeMemory();
				const float holdSeconds = defendPatrol ? kNavGoalDefendPatrolHold : kNavGoalCaptureHold;
				m_navGoal.holdUntil = now + holdSeconds;
				m_navGoal.defendHoldEntity = heldEntity;
				m_navGoal.defendHoldOrigin = m_navGoal.origin;
				const CEmpiresMod* pHeldMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
				for (const CEmpiresMod::CapturePointObservation& point : pHeldMod->getCapturePoints())
					if (point.entityIndex == heldEntity)
						m_navGoal.defendHoldOrigin = point.groundApproachKnown ? point.groundApproachOrigin : point.origin;
				RCBOT_DIAG("[RCBOT2] goal-roam defend-hold userid=%d entity=%d seconds=%.0f\n",
					engine->GetPlayerUserId(m_pEdict), heldEntity, holdSeconds);
				return true;
			}
			cancelNavigationAttempt("goal-roam-arrive");
			m_pSchedules->freeMemory();
			if (repair)
			{
				// Hand over to the nearby Engineer support now, before the next
				// goal pick takes the bot away again.
				m_engSupport.nextTime = 0.0f;
				m_navGoal.nextPick = now + 3.0f;
			}
			if (capture)
			{
				m_navGoal.holdUntil = now + kNavGoalCaptureHold;
				m_navGoal.arrivedAtCapture = true;
				m_navGoal.captureHoldProgressAt = now;
				m_navGoal.captureHoldProgress = -1;
				m_navGoal.captureHoldNudged = false;
				const CEmpiresMod* pCapMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
				for (const CEmpiresMod::CapturePointObservation& point : pCapMod->getCapturePoints())
				{
					if (point.entityIndex == m_navGoal.entity && point.progressKnown)
					{
						m_navGoal.captureHoldProgress = point.progress;
						break;
					}
				}
				const std::string startDetail = "entity=" +
					std::to_string(m_navGoal.entity) + ";navmesh-goal";
				EmpiresAnalysis::RecordBotEvent(this, "CAPTURE_STARTED",
					nullptr, startDetail.c_str());
				RCBOT_DIAG("[RCBOT2] goal-roam hold userid=%d entity=%d seconds=%.0f\n",
					engine->GetPlayerUserId(m_pEdict), m_navGoal.entity,
					kNavGoalCaptureHold);
			}
			return true;
		}

		if (now > m_navGoal.deadline)
		{
			endEmpiresNavmeshGoal("fail", "timeout", kNavGoalFailAvoid);
			cancelNavigationAttempt("goal-roam-timeout");
			m_pSchedules->freeMemory();
			return true;
		}

		// Still on the way (or another task has the bot right now).
		if (!drained)
		{
			if (!hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() == nullptr &&
				EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0)
			{
				handleEmpiresRoadMines(now);
				if (isEmpiresMineActionActive())
					return false;
				// INFANTRY_PLAN step 1: leading push bot pauses briefly for a trailing push buddy on the same goal.
				const int selfClient = engine->IndexOfEdict(m_pEdict);
				const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
				const EmpiresTeamDirector::Goal* myGoal = board != nullptr && selfClient > 0 &&
					selfClient < EmpiresTeamDirector::kMaxClients &&
					board->role[selfClient] == EmpiresTeamDirector::ROLE_PUSH ?
					EmpiresTeamDirector::RoleGoal(*board, selfClient) : nullptr;
				EmpiresHumanFeel::GroupPushInput gin;
				gin.enabled = rcbot_empires_group_push.GetBool();
				gin.cohesion = rcbot_empires_squad_cohesion.GetBool();
				gin.valid = myGoal != nullptr && myGoal->entity > 0 && !isEmpiresEngineerClass() &&
					!isEmpiresMineActionActive() &&
					!commanderDutyBlocksSideTasks() && !EmpiresLawlietBlocksSideTasks(team, selfClient) &&
					m_navGoal.type != NAVGOAL_REPAIR && m_navGoal.type != NAVGOAL_DEFEND;
				gin.goalDist = dist;
				if (gin.enabled && gin.valid)
				{
					const Vector goalPos(myGoal->pos[0], myGoal->pos[1], myGoal->pos[2]);
					const float myGoalDist = empiresNavGoalDistance2D(origin, goalPos);
					int squad = 0;
					if (gin.cohesion)
						readEmpiresIntProperty(m_pEdict, "m_iSquad", squad);
					float bestGap = 1.0e9f;
					for (int c = 1; c <= gpGlobals->maxClients && c < EmpiresTeamDirector::kMaxClients; ++c)
					{
						if (c == selfClient || board->role[c] != EmpiresTeamDirector::ROLE_PUSH)
							continue;
						const EmpiresTeamDirector::Goal* otherGoal = EmpiresTeamDirector::RoleGoal(*board, c);
						if (otherGoal == nullptr || otherGoal->entity != myGoal->entity)
							continue;
						edict_t* buddy = engine->PEntityOfEntIndex(c);
						if (buddy == nullptr || buddy->IsFree() || !CBotGlobals::entityIsAlive(buddy) ||
							CClassInterface::getTeam(buddy) != team || EmpiresPlayerLifeStateDead(buddy) ||
							EmpiresVehiclePlayerVehicle(this, buddy) >= 0)
							continue;
						int buddySquad = 0;
						if (gin.cohesion && (squad <= 0 || !readEmpiresIntProperty(buddy, "m_iSquad", buddySquad) ||
							buddySquad != squad))
							continue;
						const Vector bPos = CBotGlobals::entityOrigin(buddy);
						const float bGoalDist = empiresNavGoalDistance2D(bPos, goalPos);
						if (bGoalDist <= myGoalDist + 150.0f)
							continue; // only wait for teammates behind us
						const float gap = empiresNavGoalDistance2D(origin, bPos);
						if (gap < bestGap)
						{
							bestGap = gap;
							gin.trailingBuddy = true;
							gin.buddyUserId = engine->GetPlayerUserId(buddy);
							gin.buddyDist = gap;
						}
					}
				}
				const int prevBuddy = m_groupPushWait.buddyUserId;
				const EmpiresHumanFeel::BuddyWaitEvent gev = m_groupPushWait.update(now, gin);
				if (gev == EmpiresHumanFeel::BuddyWaitEvent::STARTED)
				{
					cancelNavigationAttempt("group-push-wait");
					m_pSchedules->freeMemory();
					holdEmpiresHealPosition();
					duck(true);
					RCBOT_DIAG("[RCBOT2] group-push wait userid=%d buddy=%d goal=%d goal_dist=%.0f gap=%.0f\n",
						engine->GetPlayerUserId(m_pEdict), m_groupPushWait.buddyUserId,
						myGoal != nullptr ? myGoal->entity : -1, dist, gin.buddyDist);
					return true;
				}
				else if (gev != EmpiresHumanFeel::BuddyWaitEvent::NONE)
				{
					const char* reason = gev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_DONE ? "joined" :
						gev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_TIMEOUT ? "timeout" : "interrupted";
					RCBOT_DIAG("[RCBOT2] group-push go userid=%d buddy=%d reason=%s\n",
						engine->GetPlayerUserId(m_pEdict), prevBuddy, reason);
					if (gev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_TIMEOUT)
					{
						RCBOT_DIAG("[RCBOT2] stall-escalate who=group-push stage=1 reason=timeout userid=%d buddy=%d\n",
							engine->GetPlayerUserId(m_pEdict), prevBuddy);
					}
				}
			}
			return false;
		}
		if (m_groupPushWait.active)
		{
			// Keep holding while waiting for the trailing push buddy to catch up.
			const int selfClient = engine->IndexOfEdict(m_pEdict);
			const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
			const EmpiresTeamDirector::Goal* myGoal = board != nullptr && selfClient > 0 &&
				selfClient < EmpiresTeamDirector::kMaxClients &&
				board->role[selfClient] == EmpiresTeamDirector::ROLE_PUSH ?
				EmpiresTeamDirector::RoleGoal(*board, selfClient) : nullptr;
			EmpiresHumanFeel::GroupPushInput gin;
			gin.enabled = rcbot_empires_group_push.GetBool();
			gin.cohesion = rcbot_empires_squad_cohesion.GetBool();
			gin.valid = myGoal != nullptr && !isEmpiresMineActionActive() &&
				!hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() == nullptr &&
				EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0;
			gin.goalDist = dist;
			if (gin.valid && m_groupPushWait.buddyUserId > 0)
			{
				if (edict_t* buddy = CBotGlobals::playerByUserId(m_groupPushWait.buddyUserId);
					buddy != nullptr && CBotGlobals::entityIsAlive(buddy) && !EmpiresPlayerLifeStateDead(buddy) &&
					CClassInterface::getTeam(buddy) == team && EmpiresVehiclePlayerVehicle(this, buddy) < 0)
				{
					const int buddyClient = engine->IndexOfEdict(buddy);
					const EmpiresTeamDirector::Goal* buddyGoal = buddyClient > 0 &&
						buddyClient < EmpiresTeamDirector::kMaxClients &&
						board->role[buddyClient] == EmpiresTeamDirector::ROLE_PUSH ?
						EmpiresTeamDirector::RoleGoal(*board, buddyClient) : nullptr;
					gin.trailingBuddy = buddyGoal != nullptr && buddyGoal->entity == myGoal->entity;
					if (gin.trailingBuddy)
						gin.buddyDist = empiresNavGoalDistance2D(origin, CBotGlobals::entityOrigin(buddy));
				}
			}
			const int prevBuddy = m_groupPushWait.buddyUserId;
			const EmpiresHumanFeel::BuddyWaitEvent gev = m_groupPushWait.update(now, gin);
			if (m_groupPushWait.active)
			{
				holdEmpiresHealPosition();
				duck(true);
				return true;
			}
			const char* reason = gev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_DONE ? "joined" :
				gev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_TIMEOUT ? "timeout" : "interrupted";
			RCBOT_DIAG("[RCBOT2] group-push go userid=%d buddy=%d reason=%s\n",
				engine->GetPlayerUserId(m_pEdict), prevBuddy, reason);
			if (gev == EmpiresHumanFeel::BuddyWaitEvent::ENDED_TIMEOUT)
			{
				RCBOT_DIAG("[RCBOT2] stall-escalate who=group-push stage=1 reason=timeout userid=%d buddy=%d\n",
					engine->GetPlayerUserId(m_pEdict), prevBuddy);
			}
			clearNavigationAttemptCooldownForStartAnchorRetry();
			requestNavigation(m_navGoal.origin, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY,
				m_navGoal.entity);
			return true;
		}

		// A stuck that taught the mesh a new block (door, crate, wall) makes the next
		// route different: that retry is free. as_escort BE base: gate, crate and
		// wall used up both retries although each one moved the route.
		const bool learned = RCBotNavMesh::BlockGeneration() != m_navGoal.blockMark;
		if (m_navGoal.attempts == 0 && !learned && (now - m_navGoal.start) < 0.5f &&
			!hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() == nullptr)
		{
			endEmpiresNavmeshGoal("fail", "no-path", kNavGoalFailAvoid);
			return true;
		}
		if (m_navGoal.attempts < kNavGoalMaxAttempts &&
			(learned || m_navGoal.retries < kNavGoalMaxRetries))
		{
			if (!EmpiresHeavyBudgetCanStart(false, dist))
				return true; // defer long retry to next server tick (+15 ms) without consuming attempt
			if (!learned)
				++m_navGoal.retries;
			++m_navGoal.attempts;
			m_navGoal.blockMark = RCBotNavMesh::BlockGeneration();
			// This is a bounded, deliberate retry after the previous route
			// drained; do not spend it on the same attempt's failure cooldown.
			clearNavigationAttemptCooldownForStartAnchorRetry();
			RCBOT_DIAG("[RCBOT2] goal-roam retry userid=%d type=%s entity=%d attempt=%d learned=%d dist=%.0f\n",
				engine->GetPlayerUserId(m_pEdict),
				empiresNavGoalTypeName(m_navGoal.type),
				m_navGoal.entity, m_navGoal.attempts, learned ? 1 : 0, dist);
			if (requestNavigation(m_navGoal.origin,
				RCBotNavigation::NavigationPolicy::NAVMESH_ONLY,
				m_navGoal.entity))
				return true;
			endEmpiresNavmeshGoal("fail", "request-rejected", kNavGoalFailAvoid);
			return true;
		}

		endEmpiresNavmeshGoal("fail", "route-ended", kNavGoalFailAvoid);
		return true;
	}

	if (!m_pSchedules->isEmpty() || now < m_navGoal.nextPick)
		return false;

	// Wave 9: Combined-arms tank support — pushing infantry without a conflicting human order
	// stage 220-400 HU beside/behind a nearby advancing friendly combat tank (within 850 HU).
	if (!isEmpiresEngineerClass() && !hasActiveHumanCommanderOrder() && !hasActiveEmpiresMoveAnchor() &&
		!commanderDutyBlocksSideTasks() && EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0 &&
		rcbot_empires_bot_squad_cohesion.GetBool())
	{
		const int selfClient = engine->IndexOfEdict(m_pEdict);
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		if (board != nullptr && selfClient > 0 && selfClient < EmpiresTeamDirector::kMaxClients &&
			board->role[selfClient] == EmpiresTeamDirector::ROLE_PUSH)
		{
			const Vector myPos = getOrigin();
			edict_t* bestTank = nullptr;
			float bestTankDist = 850.0f;
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* ve = INDEXENT(i);
				const char* vcls = ve != nullptr && !ve->IsFree() ? ve->GetClassName() : nullptr;
				if (vcls == nullptr || std::strcmp(vcls, "emp_vehicle") != 0 || !EmpiresVehicleAlive(this, ve))
					continue;
				int vTeam = -1;
				if (!readEmpiresEntityIntProperty(ve, "m_iTeamNum", vTeam) || vTeam != team)
					continue;
				int chassis = -1;
				if (!readEmpiresEntityIntProperty(ve, "m_iChassis", chassis) ||
					chassis == 0 || chassis == 1 || chassis == 4 || chassis == 8 || chassis == 9 || chassis == 12)
					continue; // skip Jeep, APC, Artillery
				const float d = empiresNavGoalDistance2D(myPos, CBotGlobals::entityOrigin(ve));
				if (d > 420.0f && d < bestTankDist)
				{
					bestTankDist = d;
					bestTank = ve;
				}
			}
			if (bestTank != nullptr)
			{
				const Vector tPos = CBotGlobals::entityOrigin(bestTank);
				const float sideAng = static_cast<float>((selfClient % 2 == 0) ? 135 : -135) * 0.01745329f;
				Vector toMe = myPos - tPos;
				toMe.z = 0.0f;
				if (toMe.Length2D() > 1.0f)
					toMe.NormalizeInPlace();
				else
					toMe = Vector(std::cos(sideAng), std::sin(sideAng), 0.0f);
				const Vector stageSpot = tPos + toMe * 300.0f;
				m_navGoal.nextPick = now + 2.5f;
				if (RCBotNavMesh::IsLoaded() &&
					requestNavigation(stageSpot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
				{
					RCBOT_DIAG("[RCBOT2] combined-arms tank-support userid=%d tank=%d dist=%.0f\n",
						engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(bestTank), bestTankDist);
					return true;
				}
			}
		}
	}

	// Wave 1 rollout lag stagger: spread the very first route planning across ~3.6 s by bot index
	// so 22-31 bots do not spike A* pathfinding on the same frame after round start.
	if (!m_normalStart.initialRolloutStaggered && m_pEdict != nullptr && engine != nullptr)
	{
		m_normalStart.initialRolloutStaggered = true;
		const float stagger = EmpiresCommanderEconomy::RolloutStaggerDelay(engine->IndexOfEdict(m_pEdict));
		if (stagger > 0.01f)
		{
			m_navGoal.nextPick = now + stagger;
			if (m_deploy.nextSearch < now + stagger)
				m_deploy.nextSearch = now + stagger + 1.0f;
			if (m_vehicle.nextDecision < now + stagger)
				m_vehicle.nextDecision = now + stagger;
			return false;
		}
	}

	// Seated in a vehicle (passenger of another bot's vehicle, run 20261113-122756 userid=7):
	// the origin is not a world position, so planning on foot fails with start-area-not-found.
	if (EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
	{
		m_navGoal.nextPick = now + 2.0f;
		return false;
	}

	if (!EmpiresHeavyBudgetCanStart(false))
		return false; // defer long goal pick to next server tick (+15 ms)
	return pickEmpiresNavmeshGoal();
}

// A flag whose approach point has no navmesh area within 120 cannot be reached on foot by the
// mesh (palmbay cp_boat: deck only by ladders from the water, nearest area the sea floor 312 below).
// Without a ground approach the flag origin is checked with more room (a trigger's origin sits above
// the floor; emp_slaughtered flag 130: nearest mesh 743 below the origin, bots stood under it).
bool EmpiresCapturePointOnMesh(const CEmpiresMod::CapturePointObservation& point)
{
	Vector onMesh;
	if (point.groundApproachKnown)
		return RCBotNavMesh::ClosestPointOnMesh(point.groundApproachOrigin, 120.0f, onMesh);
	if (!point.originKnown)
		return true;
	// A tall trigger's centre can sit a few hundred units over its floor: allow up to 400 below.
	return RCBotNavMesh::ClosestPointOnMesh(point.origin, 450.0f, onMesh) &&
		(point.origin - onMesh).Length2D() <= 200.0f && point.origin.z - onMesh.z <= 400.0f;
}

bool CBotEmpires::pickEmpiresNavmeshGoal()
{
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	const int enemyTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
	const Vector origin = getOrigin();
	const int userId = engine->GetPlayerUserId(m_pEdict);

	const unsigned curBlockGen = RCBotNavMesh::BlockGeneration();
	auto avoided = [&](const int entity)
	{
		for (const EmpiresNavGoalAvoid& slot : m_navGoal.avoid)
			if (slot.entity == entity && EmpiresGoalRoam::NoPathAvoidStillActive(
				now, slot.until, slot.resetOnBlockGen, slot.blockGen, curBlockGen))
				return true;
		return false;
	};

	std::vector<EmpiresNavGoalCandidate> tiers[NAVGOAL_TYPES];

	// 1. Capture points this team may take and does not own.
	const CEmpiresMod* pMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
	for (const CEmpiresMod::CapturePointObservation& point : pMod->getCapturePoints())
	{
		if (!point.originKnown || point.entityIndex <= 0 || avoided(point.entityIndex) ||
			EmpiresTeamDirectorIsFlagNoPath(team, point.entityIndex, curBlockGen))
			continue;
		const bool cappableKnown = team == EMP_TEAM_NF ? point.nfCappableKnown : point.beCappableKnown;
		const int cappable = team == EMP_TEAM_NF ? point.nfCappable : point.beCappable;
		if (cappableKnown && cappable == 0)
			continue;
		if (point.teamOwnerKnown && point.teamOwner == team)
			continue;
		const Vector goal = point.groundApproachKnown ? point.groundApproachOrigin : point.origin;
		if (!EmpiresCapturePointOnMesh(point))
			continue;
		tiers[NAVGOAL_CAPTURE].push_back({ point.entityIndex, goal,
			empiresNavGoalDistance2D(origin, goal), "emp_cap_point" });
	}

	EmpiresNavGoalCandidate defendFallback{ 0, Vector(0, 0, 0), 1.0e9f, "emp_cap_point" };

	const int selfClientForBoard = engine->IndexOfEdict(m_pEdict);
	const EmpiresTeamDirector::Board* roamBoard = EmpiresTeamDirectorBoard(team);
	const int myBoardFlank = (roamBoard != nullptr && roamBoard->flanks &&
		selfClientForBoard > 0 && selfClientForBoard < EmpiresTeamDirector::kMaxClients)
		? roamBoard->flank[selfClientForBoard] : EmpiresTeamDirector::FLANK_NONE;
	const EmpiresTeamDirector::Goal* myDirectorGoal = roamBoard != nullptr
		? EmpiresTeamDirector::GoalForRoam(*roamBoard, selfClientForBoard) : nullptr;
	int roamOwnClassId = -1;
	bool roamOwnClassDesired = false, roamOwnClassDesiredKnown = false;
	const char* roamOwnClassProp = nullptr;
	const bool roamIsEngineer = readEmpiresClass(m_pEdict, roamOwnClassId, roamOwnClassDesired,
		roamOwnClassDesiredKnown, roamOwnClassProp) && roamOwnClassId == EMP_CLASS_ENGINEER;
	Vector roamHomePos = vec3_origin;
	Vector roamEnemyPos = vec3_origin;
	bool roamFlankGeomKnown = false;
	if (roamBoard != nullptr && roamBoard->base.valid())
	{
		roamHomePos = Vector(roamBoard->base.pos[0], roamBoard->base.pos[1], roamBoard->base.pos[2]);
		bool enemyLive = false;
		if (EmpiresTeamIntelEnemyBase(team, roamEnemyPos, enemyLive))
		{
			roamFlankGeomKnown = true;
		}
		else
		{
			const char* enemyCvCls = team == EMP_TEAM_NF ? "emp_imp_commander" : "emp_nf_commander";
			for (int ci = gpGlobals->maxClients + 1; ci < gpGlobals->maxEntities; ++ci)
			{
				edict_t* ce = INDEXENT(ci);
				if (ce != nullptr && !ce->IsFree() && ce->GetClassName() != nullptr &&
					std::strcmp(ce->GetClassName(), enemyCvCls) == 0)
				{
					roamEnemyPos = CBotGlobals::entityOrigin(ce);
					roamFlankGeomKnown = true;
					break;
				}
			}
		}
	}
	auto roamFlankOf = [&](const Vector& pt) -> int {
		if (!roamFlankGeomKnown || roamBoard == nullptr)
			return EmpiresTeamDirector::FLANK_NONE;
		const float h[3] = { roamHomePos.x, roamHomePos.y, roamHomePos.z };
		const float en[3] = { roamEnemyPos.x, roamEnemyPos.y, roamEnemyPos.z };
		const float q[3] = { pt.x, pt.y, pt.z };
		return EmpiresTeamDirector::FlankSideOfWithBounds(h, en, q, roamBoard->laneBounds);
	};

	// 0. Defend: own points the enemy may take right now (linear maps open only the
	// front point; as_escort NF holds 1-5 and must keep BE off 5). Playtest 10.12.:
	// cap passive defend share and respect active Team Director squad assignments so a
	// 1-flag map (owned/total == 1.0) never pulls every squad & engineer across the map.
	{
		int owned = 0;
		int total = 0;
		std::vector<EmpiresNavGoalCandidate> threatened;
		std::vector<EmpiresNavGoalCandidate> attacked;
		for (const CEmpiresMod::CapturePointObservation& point : pMod->getCapturePoints())
		{
			if (!point.originKnown || point.entityIndex <= 0 || !point.teamOwnerKnown)
				continue;
			++total;
			if (point.teamOwner != team)
				continue;
			++owned;
			const bool enemyCappableKnown = team == EMP_TEAM_NF ? point.beCappableKnown : point.nfCappableKnown;
			const int enemyCappable = team == EMP_TEAM_NF ? point.beCappable : point.nfCappable;
			if (!enemyCappableKnown || enemyCappable == 0)
				continue;
			const Vector goal = point.groundApproachKnown ? point.groundApproachOrigin : point.origin;
			if (!EmpiresCapturePointOnMesh(point))
				continue;
			// Same avoid window as the other tiers: an own point without a path (no-path at
			// elapsed=0.0, Palmbay 101319: 3987x in 30 min) is not re-picked every tick.
			if (rcbot_empires_goal_alert_respect_avoid.GetBool() && avoided(point.entityIndex))
				continue;
			threatened.push_back({ point.entityIndex, goal,
				empiresNavGoalDistance2D(origin, goal), "emp_cap_point" });
			if (empiresPointUnderAttack(point, team))
				attacked.push_back(threatened.back());
		}
		int teamSize = 0;
		int teamRank = 0;
		const int self = engine->IndexOfEdict(m_pEdict);
		for (int client = 1; client <= gpGlobals->maxClients; ++client)
		{
			edict_t* pClient = INDEXENT(client);
			IPlayerInfo* pInfo = pClient != nullptr && !pClient->IsFree() && playerinfomanager != nullptr ?
				playerinfomanager->GetPlayerInfo(pClient) : nullptr;
			if (pInfo == nullptr || !pInfo->IsConnected() || pInfo->GetTeamIndex() != team)
				continue;
			if (client < self)
				++teamRank;
			++teamSize;
		}
		std::vector<EmpiresNavGoalCandidate> eligibleAttacked;
		for (const EmpiresNavGoalCandidate& a : attacked)
		{
			const bool hasOtherDirGoal = myDirectorGoal != nullptr && myDirectorGoal->valid() &&
				myDirectorGoal->entity != a.entity;
			const bool sameFlank = myBoardFlank == EmpiresTeamDirector::FLANK_NONE ||
				roamFlankOf(a.origin) == myBoardFlank;
			if (EmpiresGoalRoam::ShouldBotDefendOwnedFlag(
				true, roamIsEngineer, hasOtherDirGoal, sameFlank, a.distance,
				owned, total, teamRank, teamSize))
			{
				eligibleAttacked.push_back(a);
			}
		}
		if (!eligibleAttacked.empty())
		{
			tiers[NAVGOAL_DEFEND] = eligibleAttacked;
			RCBOT_DIAG("[RCBOT2] goal-roam defend-alarm userid=%d team=%d entity=%d\n", userId, team,
				eligibleAttacked.front().entity);
		}
		else if (!threatened.empty() && total > 0 && teamSize > 0)
		{
			std::sort(threatened.begin(), threatened.end(),
				[](const EmpiresNavGoalCandidate& a, const EmpiresNavGoalCandidate& b)
				{ return a.distance < b.distance; });
			const EmpiresNavGoalCandidate& nearestThreat = threatened.front();
			const bool hasOtherDirGoal = myDirectorGoal != nullptr && myDirectorGoal->valid() &&
				myDirectorGoal->entity != nearestThreat.entity;
			const bool sameFlank = myBoardFlank == EmpiresTeamDirector::FLANK_NONE ||
				roamFlankOf(nearestThreat.origin) == myBoardFlank;
			if (EmpiresGoalRoam::ShouldBotDefendOwnedFlag(
				false, roamIsEngineer, hasOtherDirGoal, sameFlank, nearestThreat.distance,
				owned, total, teamRank, teamSize))
			{
				EmpiresNavGoalCandidate guard = nearestThreat;
				// A Grenadier with mines left first goes to the flag itself to lay them.
				const bool grenadier = roamOwnClassId == EMP_CLASS_GRENADIER;
				const bool layMines = grenadier && countOwnEmpiresMines() < 8 && now >= m_navGoal.defendMineNext;
				Vector spot;
				if (!layMines && pickEmpiresDefendSpot(guard.origin, (m_navGoal.picks + teamRank) % 2 == 0, spot))
				{
					RCBOT_DIAG("[RCBOT2] goal-roam defend-spot userid=%d entity=%d flag=(%.0f %.0f %.0f) spot=(%.0f %.0f %.0f) dist=%.0f dz=%.0f\n",
						userId, guard.entity, guard.origin.x, guard.origin.y, guard.origin.z, spot.x, spot.y, spot.z,
						(spot - guard.origin).Length2D(), spot.z - guard.origin.z);
					guard.origin = spot;
					guard.distance = empiresNavGoalDistance2D(origin, spot);
				}
				tiers[NAVGOAL_DEFEND].push_back(guard);
			}
			else
			{
				for (const EmpiresNavGoalCandidate& candidate : threatened)
					if (candidate.distance < defendFallback.distance)
						defendFallback = candidate;
			}
		}
		else
		{
			for (const EmpiresNavGoalCandidate& candidate : threatened)
				if (candidate.distance < defendFallback.distance)
					defendFallback = candidate;
		}
	}

	// Team director (TODO 5.8 / TODO 71): a defender walks to the threatened own building on a base alert,
	// also without a bot commander's order — unless the bot is already standing directly at/in an uncaptured
	// enemy/neutral flag (< 500 HU) and the alert is only a distant refinery (not BASE_SIEGE).
	bool nearUncapturedCaptureFlag = false;
	for (const EmpiresNavGoalCandidate& cap : tiers[NAVGOAL_CAPTURE])
	{
		if (cap.distance < EmpiresGoalRoam::kFlagCaptureAlertProtectDist)
		{
			nearUncapturedCaptureFlag = true;
			break;
		}
	}
	if (const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team))
	{
		const int client = engine->IndexOfEdict(m_pEdict);
		if (board->phase == EmpiresTeamDirector::PHASE_BASE_ALERT && board->alert.valid() && client > 0 &&
			client < EmpiresTeamDirector::kMaxClients && board->role[client] == EmpiresTeamDirector::ROLE_DEFENSE)
		{
			const Vector spot(board->alert.pos[0], board->alert.pos[1], board->alert.pos[2]);
			const float alertDist = empiresNavGoalDistance2D(origin, spot);
			const bool alertIsRefinery = board->alert.kind != nullptr &&
				std::strcmp(board->alert.kind, "refinery") == 0;
			const bool protectFlag = EmpiresGoalRoam::ShouldProtectFlagCapturerFromAlert(
				nearUncapturedCaptureFlag, board->baseSiege, alertIsRefinery, alertDist);
			// The goal tick drops a goal whose entity class differs from the stored one: real class name.
			edict_t* alertEdict = board->alert.entity > 0 ? INDEXENT(board->alert.entity) : nullptr;
			const char* alertClass = alertEdict != nullptr && !alertEdict->IsFree() ? alertEdict->GetClassName() : nullptr;
			// A base alert the bot just failed to reach (no-path / route-ended / timeout set an avoid
			// window) is not re-picked every 0.1 s: the bot takes another goal until the window ends.
			if (protectFlag)
			{
				// Keep capturing the adjacent enemy/neutral flag instead of abandoning it for a distant refinery.
			}
			else if (alertClass != nullptr && rcbot_empires_goal_alert_respect_avoid.GetBool() &&
				avoided(board->alert.entity))
			{
				if (m_navGoal.alertSkipEntity != board->alert.entity)
				{
					m_navGoal.alertSkipEntity = board->alert.entity;
					RCBOT_DIAG("[RCBOT2] stall-escalate who=goal-roam stage=2 reason=base-alert-unreachable userid=%d entity=%d kind=%s dist=%.0f\n",
						userId, board->alert.entity, board->alert.kind, alertDist);
				}
			}
			else if (alertClass != nullptr && alertDist > 600.0f)
			{
				m_navGoal.alertSkipEntity = 0;
				tiers[NAVGOAL_DEFEND].clear();
				tiers[NAVGOAL_DEFEND].push_back({ board->alert.entity, spot, alertDist,
					alertClass });
				RCBOT_DIAG("[RCBOT2] goal-roam base-alert userid=%d team=%d entity=%d kind=%s reason=%s dist=%.0f\n",
					userId, team, board->alert.entity, board->alert.kind, board->alertReason,
					alertDist);
			}
		}
		// TODO 63: Squad members and lane engineers run to defend/repair their lane's damaged (< 50% HP) finished building.
		else if (const EmpiresTeamDirector::Goal* ld = EmpiresTeamDirector::LaneBuildingDefendGoal(*board, client))
		{
			const Vector spot(ld->pos[0], ld->pos[1], ld->pos[2]);
			const float ldDist = empiresNavGoalDistance2D(origin, spot);
			const bool ldIsRefinery = ld->kind != nullptr && std::strcmp(ld->kind, "refinery") == 0;
			const bool protectFlag = EmpiresGoalRoam::ShouldProtectFlagCapturerFromAlert(
				nearUncapturedCaptureFlag, board->baseSiege, ldIsRefinery, ldDist);
			edict_t* ldEdict = ld->entity > 0 ? INDEXENT(ld->entity) : nullptr;
			const char* ldClass = ldEdict != nullptr && !ldEdict->IsFree() ? ldEdict->GetClassName() : nullptr;
			if (!protectFlag && ldClass != nullptr && !avoided(ld->entity) && ldDist > 450.0f)
			{
				tiers[NAVGOAL_DEFEND].clear();
				tiers[NAVGOAL_DEFEND].push_back({ ld->entity, spot, ldDist, ldClass });
				RCBOT_DIAG("[RCBOT2] goal-roam lane-defend-building userid=%d team=%d lane=%s entity=%d kind=%s dist=%.0f\n",
					userId, team, EmpiresTeamDirector::FlankName(board->flank[client]), ld->entity, ld->kind,
					ldDist);
			}
		}
	}

	// 2-4. Resource points, enemy buildings, enemy commander from the entity list.
	const char* enemyCommanderClass = team == EMP_TEAM_NF ? "emp_imp_commander" : "emp_nf_commander";
	// Engineers look after their team's buildings first: damaged ones and ones still
	// under construction (both have health below max). At the building the existing
	// nearby repair (Engineer support, 400 window) takes over.
	int ownClassId = -1;
	bool ownClassDesired = false;
	bool ownClassDesiredKnown = false;
	const char* ownClassProperty = nullptr;
	const bool engineer = readEmpiresClass(m_pEdict, ownClassId, ownClassDesired, ownClassDesiredKnown,
		ownClassProperty) && ownClassId == EMP_CLASS_ENGINEER;
	std::vector<Vector> ownRefineries;
	int intelHiddenGoals = 0; // 3.20 diagnostic
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* pEdict = INDEXENT(index);
		if (pEdict == nullptr || pEdict->IsFree() || pEdict->GetIServerEntity() == nullptr)
			continue;
		const char* className = pEdict->GetClassName();
		if (className == nullptr)
			continue;

		int type = -1;
		if (std::strcmp(className, "emp_resource_point") == 0)
			type = NAVGOAL_RESOURCE;
		else if (std::strcmp(className, enemyCommanderClass) == 0 && EmpiresVehicleAlive(this, pEdict))
			type = NAVGOAL_COMMANDER;
		else if (std::strncmp(className, "emp_building_", 13) == 0 &&
			std::strstr(className, "physbox") == nullptr &&
			std::strstr(className, "panel") == nullptr)
		{
			int buildingTeam = -1;
			if (!readEmpiresEntityIntProperty(pEdict, "m_iTeamNum", buildingTeam) ||
				(buildingTeam != EMP_TEAM_NF && buildingTeam != EMP_TEAM_BE))
			{
				buildingTeam = std::strncmp(className, "emp_building_nf_", 16) == 0 ? EMP_TEAM_NF :
					(std::strncmp(className, "emp_building_imp_", 17) == 0 ? EMP_TEAM_BE : -1);
			}
			if (buildingTeam == team && std::strstr(className, "refinery") != nullptr)
				ownRefineries.push_back(CBotGlobals::entityOrigin(pEdict));
			int health = 0, maxHealth = 0;
			const bool hasHealth = readEmpiresEntityIntProperty(pEdict, "m_iHealth", health);
			if (buildingTeam == enemyTeam && hasHealth && health > 0)
				type = NAVGOAL_BUILDING;
			if (engineer && buildingTeam == team &&
				isEmpiresRepairableBuildingClass(className, team) &&
				hasHealth && readEmpiresEntityIntProperty(pEdict, "m_iMaxHealth", maxHealth) &&
				health > 0 && health < maxHealth)
				type = NAVGOAL_REPAIR;
		}
		// 3.20: an enemy building or CV is a goal only once the team knows it (board); resources, flags
		// and the director's enemy-base push goal stay as fallbacks.
		if ((type == NAVGOAL_BUILDING || type == NAVGOAL_COMMANDER) && !EmpiresTeamIntelKnows(team, pEdict))
		{
			++intelHiddenGoals;
			continue;
		}
		if (type < 0 || avoided(index))
			continue;
		Vector goal = CBotGlobals::entityOrigin(pEdict);
		if (type == NAVGOAL_REPAIR)
		{
			// Playtest 10.12.: Keep lane-assigned squad engineers near their own sector/flank
			// instead of hiking 14,000 HU across the map to repair a distant opposite-flank turret.
			if (myBoardFlank != EmpiresTeamDirector::FLANK_NONE)
			{
				const bool isMainCore = std::strstr(className, "barracks") != nullptr ||
					std::strstr(className, "vehiclefactory") != nullptr ||
					std::strstr(className, "radar") != nullptr;
				const float bDistFromBot = empiresNavGoalDistance2D(origin, goal);
				const float bDistFromCv = roamFlankGeomKnown ? empiresNavGoalDistance2D(roamHomePos, goal) : 1.0e9f;
				const float eDistFromCv = roamFlankGeomKnown ? empiresNavGoalDistance2D(roamHomePos, origin) : 1.0e9f;
				if (!EmpiresGoalRoam::ShouldEngineerRoamRepairBuilding(
					true, myBoardFlank, roamFlankOf(goal), bDistFromBot,
					isMainCore, bDistFromCv, eDistFromCv))
					continue;
			}
			// The kit reaches 100: stand right at the building, on its floor, on the
			// side facing us (as_escort turret 292: routes to its origin ended one
			// storey up, 300-430 away).
			if (!findEmpiresBuildingApproachPoint(pEdict, origin, 40.0f, false, goal))
				continue;
		}
		else if (type == NAVGOAL_BUILDING || type == NAVGOAL_COMMANDER)
		{
			// Building and CV origins sit inside solid hulls; route to a walkable mesh
			// point outside the hull facing us instead of failing with route-ended.
			// Scouts stand closer to buildings so IN_USE sabotage reaches (TODO 3.23).
			const float extra = type == NAVGOAL_COMMANDER ? 180.0f :
				(ownClassId == EMP_CLASS_SCOUT ? 48.0f : 120.0f);
			if (!findEmpiresBuildingApproachPoint(pEdict, origin, extra, true, goal))
				continue;
		}
		else if (type == NAVGOAL_RESOURCE && rcbot_empires_ref_standoff.GetFloat() > 0.0f)
		{
			// Guard the point from a distance, on our side of it, each bot at another angle: the refinery needs the place.
			const float standoff = rcbot_empires_ref_standoff.GetFloat();
			const float base = std::atan2(origin.y - goal.y, origin.x - goal.x) +
				0.6f * static_cast<float>((engine->IndexOfEdict(m_pEdict) % 5) - 2);
			const Vector point = goal;
			for (int step = 0; step < 8; ++step)
			{
				const float yaw = base + static_cast<float>((step + 1) / 2) * (step % 2 == 1 ? 0.785398f : -0.785398f);
				Vector onMesh;
				if (RCBotNavMesh::ClosestPointOnMesh(point + Vector(std::cos(yaw), std::sin(yaw), 0.0f) * standoff, 200.0f, onMesh) &&
					(onMesh - point).Length2D() > standoff * 0.75f && std::fabs(onMesh.z - point.z) < 250.0f)
				{
					goal = onMesh;
					break;
				}
			}
		}
		float candDist = empiresNavGoalDistance2D(origin, goal);
		if (rcbot_empires_personalities.GetBool())
		{
			const EmpiresHumanFeel::PersonalityWeights pw = getEmpiresPersonalityWeights();
			if (type == NAVGOAL_REPAIR || type == NAVGOAL_DEFEND)
				candDist *= pw.repairGoalBias;
			else if (type == NAVGOAL_BUILDING || type == NAVGOAL_RESOURCE)
				candDist *= pw.sabotageGoalBias;
		}
		tiers[type].push_back({ index, goal, candDist, className });
	}

	// A resource point counts as ours when one of our refineries stands on it.
	std::vector<EmpiresNavGoalCandidate>& resources = tiers[NAVGOAL_RESOURCE];
	resources.erase(std::remove_if(resources.begin(), resources.end(),
		[&](const EmpiresNavGoalCandidate& candidate)
		{
			for (const Vector& refinery : ownRefineries)
				if (empiresNavGoalDistance2D(refinery, candidate.origin) < 300.0f)
					return true;
			return false;
		}), resources.end());

	// Nothing inside the circle of a turret that shot us: wait outside instead.
	// Routes go around the circle (SetTeamDangerCircle) when a detour exists; entering it costs
	// +30000, so with no detour (emp_dmz_b1, gates shut) a route may still pass through it.
	for (std::vector<EmpiresNavGoalCandidate>& list : tiers)
		list.erase(std::remove_if(list.begin(), list.end(),
			[&](const EmpiresNavGoalCandidate& candidate) { return isInsideEmpiresTurretThreat(candidate.origin); }),
			list.end());

	if (RCBotNavMesh::IsLoaded())
	{
		for (std::vector<EmpiresNavGoalCandidate>& list : tiers)
			list.erase(std::remove_if(list.begin(), list.end(),
				[&](const EmpiresNavGoalCandidate& candidate)
				{ return !RCBotNavMesh::CanReachComponent(origin, candidate.origin); }),
				list.end());
	}

	// Team director sector (TODO 5.8): a bot on its own bot commander's sector order stays in the sector
	// once there: goals farther than kSectorRadius from the order spot go, with none left it holds a defend
	// spot there (no blind push past a hold goal; palmbay 20261121-153845: 75 leash rearms in 15 min).
	if (m_commanderMove.orderType == 2 && m_commanderMove.routeIssued && !m_commanderMove.failed &&
		EmpiresCommanderOrderIsOurs(team, engine->IndexOfEdict(m_pEdict)))
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		const EmpiresTeamDirector::Goal* goal = board != nullptr ?
			EmpiresTeamDirector::RoleGoal(*board, engine->IndexOfEdict(m_pEdict)) : nullptr;
		edict_t* goalEdict = goal != nullptr && goal->entity > 0 ? INDEXENT(goal->entity) : nullptr;
		const char* goalClass = goalEdict != nullptr && !goalEdict->IsFree() ? goalEdict->GetClassName() : nullptr;
		// Only hold the bot inside kSectorRadius while the director still owns a live sector goal for it;
		// once the role ended or its target vanished, fall through to normal global goals instead of idling
		// on goal-roam none (canyon 20261128-215254: #4 stood frozen 45 s on no-candidates).
		if (goalClass != nullptr)
		{
			constexpr float kSectorRadius = 450.0f;
			const Vector sector = m_commanderMove.target;
			bool any = false;
			for (std::vector<EmpiresNavGoalCandidate>& list : tiers)
			{
				list.erase(std::remove_if(list.begin(), list.end(),
					[&](const EmpiresNavGoalCandidate& candidate)
					{ return empiresNavGoalDistance2D(candidate.origin, sector) > kSectorRadius; }),
					list.end());
				any = any || !list.empty();
			}
			if (!any)
			{
				// As a DEFEND goal a flag the enemy (or nobody) holds is dropped at once (point-lost): no fallback
				// on it (palmbay 20261128-145417: flag 131, ~650 plans a minute).
				if (std::strcmp(goalClass, "emp_cap_point") == 0)
				{
					for (const CEmpiresMod::CapturePointObservation& point : pMod->getCapturePoints())
					{
						if (point.entityIndex != goal->entity)
							continue;
						if (!EmpiresGoalRoam::SectorHoldEntityUsable(true, point.teamOwnerKnown, point.teamOwner, team))
						{
							RCBOT_DIAG("[RCBOT2] goal-roam sector-hold skip userid=%d entity=%d reason=flag-not-ours owner=%d\n",
								userId, goal->entity, point.teamOwner);
							goalClass = nullptr;
						}
						break;
					}
				}
				Vector spot;
				if (EmpiresGoalRoam::ShouldEmitSectorHoldFallback(goalClass != nullptr, avoided(goal->entity)) &&
					(pickEmpiresDefendSpot(sector, (m_navGoal.picks % 2) == 0, spot, 120.0f, 420.0f, &origin) ||
					 pickEmpiresDefendSpot(origin, (m_navGoal.picks % 2) == 0, spot, 150.0f, 420.0f, &origin)))
				{
					// Real class name: the goal tick drops goals whose entity class differs (entity-gone loop,
					// palmbay 20261121-154453: 18249 picks with class sector-hold).
					tiers[NAVGOAL_DEFEND].push_back({ goal->entity, spot,
						empiresNavGoalDistance2D(origin, spot), goalClass });
				}
			}
		}
	}

	const int selfIndex = engine->IndexOfEdict(m_pEdict);

	// TODO 72 (Wave 2): Resume the objective that was briefly interrupted by hurt-cover/revive/heal
	// instead of rotating picks to another target on every tactical interruption.
	bool resumePicked = false;
	int resumeTier = -1;
	EmpiresNavGoalCandidate resumeChoice{};
	if (m_navGoal.resumeEntity > 0 && m_navGoal.resumeType >= 0 && m_navGoal.resumeType < NAVGOAL_TYPES)
	{
		const EmpiresTeamDirector::Board* rBoard = EmpiresTeamDirectorBoard(team);
		const bool urgentOverride = (rBoard != nullptr && (rBoard->baseSiege || rBoard->allDefend)) ||
			(!tiers[NAVGOAL_DEFEND].empty() && m_navGoal.resumeType != NAVGOAL_DEFEND) ||
			(!tiers[NAVGOAL_REPAIR].empty() && m_navGoal.resumeType != NAVGOAL_REPAIR);
		const EmpiresNavGoalCandidate* foundResume = nullptr;
		for (const EmpiresNavGoalCandidate& cand : tiers[m_navGoal.resumeType])
		{
			if (cand.entity == m_navGoal.resumeEntity)
			{
				foundResume = &cand;
				break;
			}
		}
		if (EmpiresGoalRoam::ShouldResumeInterruptedGoal(
			m_navGoal.resumeEntity, m_navGoal.resumeType, now, m_navGoal.resumeUntil,
			foundResume != nullptr, urgentOverride))
		{
			resumePicked = true;
			resumeTier = m_navGoal.resumeType;
			resumeChoice = *foundResume;
			RCBOT_DIAG("[RCBOT2] goal-roam resume userid=%d team=%d type=%s entity=%d dist=%.0f\n",
				userId, team, empiresNavGoalTypeName(resumeTier), resumeChoice.entity, resumeChoice.distance);
		}
		m_navGoal.resumeEntity = -1;
		m_navGoal.resumeType = -1;
		m_navGoal.resumeUntil = 0.0f;
	}

	// Team director flank/objective priority: when no commander order is active and no urgent
	// repair or defend target exists, follow the Team Director's assigned flank goal directly
	// so squads split onto separate nearest resource/flag targets from second 1 instead of
	// piling onto a single capture point while waiting for commander orders.
	bool directorPicked = resumePicked;
	int directorTier = resumePicked ? resumeTier : -1;
	EmpiresNavGoalCandidate directorChoice = resumeChoice;
	if (!resumePicked && m_commanderMove.orderType == 0 && !hasActiveHumanCommanderOrder() &&
		tiers[NAVGOAL_REPAIR].empty() && tiers[NAVGOAL_DEFEND].empty())
	{
		if (const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team))
		{
			const EmpiresTeamDirector::Goal* dirGoal = EmpiresTeamDirector::GoalForRoam(*board, selfIndex);
			if (dirGoal != nullptr && dirGoal->entity > 0)
			{
				static const int kOffensiveTiers[] = {
					NAVGOAL_CAPTURE, NAVGOAL_RESOURCE, NAVGOAL_BUILDING, NAVGOAL_COMMANDER
				};
				for (const int t : kOffensiveTiers)
				{
					for (const EmpiresNavGoalCandidate& cand : tiers[t])
					{
						if (cand.entity == dirGoal->entity)
						{
							directorPicked = true;
							directorTier = t;
							directorChoice = cand;
							break;
						}
					}
					if (directorPicked)
						break;
				}
				if (directorPicked)
				{
					const int flank = (selfIndex > 0 && selfIndex < EmpiresTeamDirector::kMaxClients)
						? board->flank[selfIndex] : EmpiresTeamDirector::FLANK_NONE;
					RCBOT_DIAG("[RCBOT2] goal-roam director-pick userid=%d team=%d flank=%s type=%s entity=%d dist=%.0f\n",
						userId, team, EmpiresTeamDirector::FlankName(flank),
						empiresNavGoalTypeName(directorTier), directorChoice.entity, directorChoice.distance);
				}
			}
		}
	}

	// Playtest 10.12.: When a lane-assigned bot's exact director goal is temporarily unavailable
	// (e.g. blocked by turret-threat or avoid cooldown), keep the fallback on its OWN flank (or
	// near its director goal) instead of jumping 11,800 HU across the map to another lane's flag.
	if (!directorPicked && myBoardFlank != EmpiresTeamDirector::FLANK_NONE &&
		tiers[NAVGOAL_REPAIR].empty() && tiers[NAVGOAL_DEFEND].empty() &&
		m_commanderMove.orderType == 0 && !hasActiveHumanCommanderOrder())
	{
		static const int kFlankFallbackTiers[] = {
			NAVGOAL_CAPTURE, NAVGOAL_BUILDING, NAVGOAL_RESOURCE, NAVGOAL_COMMANDER
		};
		const bool hasDirSpot = myDirectorGoal != nullptr && myDirectorGoal->valid();
		const Vector dirSpot = hasDirSpot
			? Vector(myDirectorGoal->pos[0], myDirectorGoal->pos[1], myDirectorGoal->pos[2])
			: vec3_origin;
		float bestFlankDist = 1.0e9f;
		for (const int t : kFlankFallbackTiers)
		{
			for (const EmpiresNavGoalCandidate& cand : tiers[t])
			{
				const bool sameFlank = roamFlankOf(cand.origin) == myBoardFlank;
				const bool nearDir = hasDirSpot && empiresNavGoalDistance2D(cand.origin, dirSpot) <= 3500.0f;
				if (!sameFlank && !nearDir)
					continue;
				if (!directorPicked || cand.distance < bestFlankDist)
				{
					directorPicked = true;
					directorTier = t;
					directorChoice = cand;
					bestFlankDist = cand.distance;
				}
			}
			if (directorPicked)
				break;
		}
	}

	int tier = directorPicked ? directorTier : 0;
	if (!directorPicked)
	{
		while (tier < NAVGOAL_TYPES && tiers[tier].empty())
			++tier;
		// Outside the defender share but nothing to attack (as_escort: NF cannot leave through the BE gate,
		// the last of five NF bots stood at the spawn): guard the threatened flag like the others.
		if (tier >= NAVGOAL_TYPES && defendFallback.entity > 0 && rcbot_empires_defend_fallback.GetBool())
		{
			Vector spot;
			if (pickEmpiresDefendSpot(defendFallback.origin, m_navGoal.picks % 2 == 0, spot))
			{
				defendFallback.origin = spot;
				defendFallback.distance = empiresNavGoalDistance2D(origin, spot);
			}
			RCBOT_DIAG("[RCBOT2] goal-roam defend-fallback userid=%d team=%d entity=%d dist=%.0f\n",
				userId, team, defendFallback.entity, defendFallback.distance);
			tiers[NAVGOAL_DEFEND].push_back(defendFallback);
			tier = NAVGOAL_DEFEND;
		}
		if (tier >= NAVGOAL_TYPES)
		{
			m_navGoal.nextPick = now + kNavGoalNoneRetry;
			RCBOT_DIAG("[RCBOT2] goal-roam none userid=%d team=%d reason=no-candidates\n", userId, team);
			return false;
		}
	}

	// Spread teammates: rank of this bot among living team members by index.
	int rank = 0;
	for (int client = 1; client < selfIndex && client <= gpGlobals->maxClients; ++client)
	{
		edict_t* pClient = INDEXENT(client);
		IPlayerInfo* pInfo = pClient != nullptr && !pClient->IsFree() && playerinfomanager != nullptr ?
			playerinfomanager->GetPlayerInfo(pClient) : nullptr;
		if (pInfo != nullptr && pInfo->IsConnected() && pInfo->GetTeamIndex() == team)
			++rank;
	}

	EmpiresNavGoalCandidate choice{};
	int candidateCount = 1;
	if (directorPicked)
	{
		choice = directorChoice;
		candidateCount = static_cast<int>(tiers[tier].size());
	}
	else
	{
		std::vector<EmpiresNavGoalCandidate>& candidates = tiers[tier];
		std::sort(candidates.begin(), candidates.end(),
			[](const EmpiresNavGoalCandidate& a, const EmpiresNavGoalCandidate& b)
			{
				return a.distance < b.distance;
			});
		choice = candidates[(static_cast<unsigned>(rank) + m_navGoal.picks) % candidates.size()];
		candidateCount = static_cast<int>(candidates.size());
	}
	++m_navGoal.picks;

	if (!requestNavigation(choice.origin, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY,
		choice.entity))
	{
		m_navGoal.nextPick = now + kNavGoalNoneRetry;
		RCBOT_DIAG("[RCBOT2] goal-roam none userid=%d team=%d reason=request-rejected\n", userId, team);
		return false;
	}

	m_navGoal.active = true;
	m_navGoal.type = tier;
	m_navGoal.entity = choice.entity;
	snprintf(m_navGoal.cls, sizeof(m_navGoal.cls), "%s", choice.className);
	m_navGoal.origin = choice.origin;
	m_navGoal.start = now;
	// Generous: bots run ~190 u/s; allow detours and short fights.
	m_navGoal.deadline = now + 30.0f + choice.distance / 100.0f;
	m_navGoal.retries = 0;
	m_navGoal.attempts = 0;
	m_navGoal.blockMark = RCBotNavMesh::BlockGeneration();
	RCBOT_DIAG("[RCBOT2] goal-roam pick userid=%d team=%d type=%s entity=%d class=%s pos=(%.0f %.0f %.0f) dist=%.0f rank=%d candidates=%d deadline=%.0f intel_hidden=%d\n",
		userId, team, empiresNavGoalTypeName(tier), choice.entity, choice.className,
		choice.origin.x, choice.origin.y, choice.origin.z, choice.distance, rank,
		candidateCount, m_navGoal.deadline - now, intelHiddenGoals);
	return true;
}

int CBotEmpires::countOwnEmpiresMines(std::vector<Vector>* positions)
{
	const int team = getTeam();
	const char* expected = team == EMP_TEAM_NF ? "emp_nf_mine_grenade_projectile" :
		(team == EMP_TEAM_BE ? "emp_imp_mine_grenade_projectile" : nullptr);
	if (expected == nullptr || m_pEdict == nullptr)
		return 0;
	const int self = engine->IndexOfEdict(m_pEdict);
	int count = 0;
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* pMine = INDEXENT(index);
		if (pMine == nullptr || pMine->IsFree() || pMine->GetClassName() == nullptr ||
			std::strcmp(pMine->GetClassName(), expected) != 0)
			continue;
		int owner = -1;
		if (!readEmpiresWeaponHandleProperty(pMine, "m_hThrower", owner) || owner <= 0)
			readEmpiresWeaponHandleProperty(pMine, "m_hOwnerEntity", owner);
		if (owner != self)
			continue;
		++count;
		if (positions != nullptr)
			positions->push_back(CBotGlobals::entityOrigin(pMine));
	}
	return count;
}

// Grenadier on a defended point lays mines in a ring (vehicles come for the
// flag). The game allows 8 live mines per player; a 9th detonates the oldest,
// so the bot stops at 8 wherever they lie.
void CBotEmpires::handleEmpiresDefendMines(const float now)
{
	constexpr int kMaxMines = 8;
	constexpr float kRingRadius = 250.0f;
	if (isEmpiresMineActionActive() || now < m_navGoal.defendMineNext)
		return;
	if (empiresNavGoalDistance2D(getOrigin(), m_navGoal.defendHoldOrigin) > 400.0f)
		return; // holding a spread spot, too far to throw onto the flag ring
	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classProperty = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classProperty) ||
		classId != EMP_CLASS_GRENADIER)
	{
		m_navGoal.defendMineNext = now + 30.0f;
		return;
	}
	const int userId = engine->GetPlayerUserId(m_pEdict);
	std::vector<Vector> mines;
	const int own = countOwnEmpiresMines(&mines);
	if (own >= kMaxMines)
	{
		if (!m_navGoal.defendMineFullLogged)
		{
			m_navGoal.defendMineFullLogged = true;
			std::string list;
			for (const Vector& mine : mines)
				list += " " + std::to_string(static_cast<int>((mine - m_navGoal.defendHoldOrigin).Length2D()));
			RCBOT_DIAG("[RCBOT2] defend-mine full userid=%d flag=%d own=%d dist_to_flag=%s\n",
				userId, m_navGoal.defendHoldEntity, own, list.c_str());
		}
		m_navGoal.defendMineNext = now + 5.0f;
		return;
	}
	m_navGoal.defendMineFullLogged = false;

	const float angle = static_cast<float>(own) * (2.0f * static_cast<float>(M_PI) / kMaxMines);
	const Vector aim = m_navGoal.defendHoldOrigin +
		Vector(std::cos(angle) * kRingRadius, std::sin(angle) * kRingRadius, 0.0f);
	setLookVector(aim);
	setLookAtTask(LOOK_VECTOR, 1.0f);
	if (m_navGoal.defendMineAimUntil <= 0.0f)
	{
		m_navGoal.defendMineAimUntil = now + 0.8f; // turn toward the slot first
		return;
	}
	if (now < m_navGoal.defendMineAimUntil)
		return;
	m_navGoal.defendMineAimUntil = 0.0f;
	if (requestEmpiresMineFireOnce())
	{
		m_navGoal.defendMineNext = now + 1.5f;
		RCBOT_DIAG("[RCBOT2] defend-mine throw userid=%d flag=%d slot=%d own_before=%d aim=(%.0f %.0f %.0f)\n",
			userId, m_navGoal.defendHoldEntity, own, own, aim.x, aim.y, aim.z);
	}
	else
	{
		m_navGoal.defendMineNext = now + 15.0f;
		RCBOT_DIAG("[RCBOT2] defend-mine unavailable userid=%d flag=%d own=%d\n",
			userId, m_navGoal.defendHoldEntity, own);
	}
}

// TODO 5.31 / 5.25: Grenadiers on foot lay anti-tank road mines along contested front lanes,
// capture points, mid-map resource nodes and known enemy vehicle routes (up to 8 live mines).
void CBotEmpires::handleEmpiresRoadMines(const float now)
{
	if (!rcbot_empires_road_mines.GetBool() || isEmpiresMineActionActive() || now < m_mine.roadMineNext ||
		m_pEdict == nullptr || m_pEdict->IsFree() || engine == nullptr || gpGlobals == nullptr)
		return;
	if (commanderDutyBlocksSideTasks() || m_buildingAttack.mode != 0 ||
		m_turretAttack.rocketUntil > 0.0f || isEmpiresMortarActionActive())
		return;
	int classId = -1;
	bool classDesired = false, classDesiredKnown = false;
	const char* classProperty = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classProperty) ||
		classId != EMP_CLASS_GRENADIER)
	{
		m_mine.roadMineNext = now + 30.0f;
		return;
	}
	m_mine.roadMineNext = now + 6.0f;
	const int team = getTeam();
	const Vector origin = getOrigin();
	std::vector<Vector> mines;
	const int own = countOwnEmpiresMines(&mines);
	float nearestMine = 1.0e9f;
	for (const Vector& m : mines)
		nearestMine = (std::min)(nearestMine, empiresNavGoalDistance2D(origin, m));

	// Keep clear of own buildings/factory exits and detect whether we are on a meaningful front lane.
	float nearestOwnBuilding = 1.0e9f;
	bool onHotFrontLane = false;
	for (int idx = gpGlobals->maxClients + 1; idx < gpGlobals->maxEntities; ++idx)
	{
		edict_t* e = INDEXENT(idx);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
			continue;
		const char* cls = e->GetClassName();
		if (std::strncmp(cls, "emp_building_", 13) == 0 && CClassInterface::getTeam(e) == team)
		{
			const float d = empiresNavGoalDistance2D(origin, CBotGlobals::entityOrigin(e));
			nearestOwnBuilding = (std::min)(nearestOwnBuilding, d);
		}
		else if (!onHotFrontLane && std::strcmp(cls, "emp_resource_point") == 0 &&
			empiresNavGoalDistance2D(origin, CBotGlobals::entityOrigin(e)) <= 800.0f)
		{
			onHotFrontLane = true;
		}
	}
	if (!onHotFrontLane)
	{
		if (const CEmpiresMod* pMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod()))
		{
			for (const CEmpiresMod::CapturePointObservation& pt : pMod->getCapturePoints())
			{
				const Vector anchor = pt.groundApproachKnown ? pt.groundApproachOrigin : pt.origin;
				if (empiresNavGoalDistance2D(origin, anchor) <= 900.0f)
				{
					onHotFrontLane = true;
					break;
				}
			}
		}
	}
	if (!onHotFrontLane)
	{
		if (const EmpiresTeamIntel::Board* intel = EmpiresTeamIntelBoard(team))
		{
			for (const EmpiresTeamIntel::Contact& c : intel->contacts)
			{
				if (!c.active(now))
					continue;
				if (c.kind != EmpiresTeamIntel::CONTACT_VEHICLE && c.kind != EmpiresTeamIntel::CONTACT_APC)
					continue;
				const float dx = c.pos[0] - origin.x;
				const float dy = c.pos[1] - origin.y;
				if (dx * dx + dy * dy <= 1400.0f * 1400.0f)
				{
					onHotFrontLane = true;
					break;
				}
			}
		}
	}
	if (!EmpiresHumanFeel::RoadMinePlacementAllowed(true, own, nearestMine, nearestOwnBuilding, onHotFrontLane))
		return;

	Vector fwd;
	AngleVectors(m_vViewAngles, &fwd);
	fwd.z = 0.0f;
	if (fwd.Length2D() > 0.1f)
		fwd.NormalizeInPlace();
	else
		fwd = Vector(1.0f, 0.0f, 0.0f);
	const Vector aim = origin + fwd * 80.0f;
	setLookVector(aim);
	setLookAtTask(LOOK_VECTOR, 0.8f);
	if (requestEmpiresMineFireOnce())
	{
		m_mine.roadMineNext = now + 14.0f;
		RCBOT_DIAG("[RCBOT2] road-mine throw userid=%d own_before=%d pos=(%.0f %.0f %.0f)\n",
			engine->GetPlayerUserId(m_pEdict), own, origin.x, origin.y, origin.z);
	}
	else
	{
		m_mine.roadMineNext = now + 20.0f;
	}
}

namespace
{
// button -> (userid, until in curtime); cleared on map change
std::vector<std::pair<int, std::pair<int, float>>> s_doorButtonClaims;
}

// A map button that opens a closed door nearby: walk to it, look at it, press use once.
// as_escort: BE spawns behind gate door1; 60 s after spawn button control1 unlocks and
// toggles it. One bot per button; the door leaving its closed rest ends the job.
bool CBotEmpires::handleEmpiresDoorButton()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pSchedules == nullptr ||
		m_pEdict == nullptr || m_pEdict->IsFree())
		return false;
	constexpr float useRange = 72.0f;
	auto& s_claims = s_doorButtonClaims;
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	const int userId = engine->GetPlayerUserId(m_pEdict);
	const Vector origin = getOrigin();
	auto claimOf = [&](int button) -> std::pair<int, float>* {
		for (auto& claim : s_claims)
			if (claim.first == button)
				return &claim.second;
		s_claims.emplace_back(button, std::make_pair(-1, 0.0f));
		return &s_claims.back().second;
	};
	auto finish = [&](const char* reason, float retry) {
		RCBOT_DIAG("[RCBOT2] door-button end userid=%d button=%d door=%d reason=%s bot=(%.0f %.0f %.0f)\n",
			userId, m_doorButton.button, m_doorButton.door, reason, origin.x, origin.y, origin.z);
		std::pair<int, float>* claim = claimOf(m_doorButton.button);
		if (claim->first == userId)
			claim->second = 0.0f;
		m_doorButton.button = -1;
		m_doorButton.next = now + retry;
		if (m_doorButton.moving)
			cancelNavigationAttempt("door-button-end");
		m_doorButton.moving = false;
	};

	auto buttonClearFrom = [&](const Vector& fromStand, const Vector& buttonPos, int buttonEntIndex, bool* directHit = nullptr) -> bool {
		if (directHit != nullptr)
			*directHit = false;
		if (enginetrace == nullptr)
			return true;
		edict_t* buttonEdict = buttonEntIndex > 0 ? INDEXENT(buttonEntIndex) : nullptr;
		CBaseEntity* buttonBase = buttonEdict != nullptr && !buttonEdict->IsFree() && buttonEdict->GetUnknown() != nullptr ?
			buttonEdict->GetUnknown()->GetBaseEntity() : nullptr;
		class ButtonLosFilter : public CTraceFilter
		{
		public:
			explicit ButtonLosFilter(const IHandleEntity* self) : m_self(self) {}
			bool ShouldHitEntity(IHandleEntity* entity, int) override
			{
				if (entity == m_self)
					return false;
				IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
				CBaseEntity* base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
				edict_t* e = base != nullptr && servergameents != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
				const char* cls = e != nullptr ? e->GetClassName() : nullptr;
				return cls == nullptr || std::strcmp(cls, "player") != 0;
			}
		private:
			const IHandleEntity* m_self;
		} filter(m_pEdict->GetIServerEntity());
		Ray_t ray;
		ray.Init(fromStand + Vector(0.0f, 0.0f, 50.0f), buttonPos);
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_SOLID, &filter, &hit);
		const bool direct = buttonBase != nullptr && hit.m_pEnt == buttonBase;
		if (directHit != nullptr)
			*directHit = direct;
		if (direct)
			return true;
		return !hit.startsolid && (hit.fraction >= 1.0f || (hit.endpos - buttonPos).Length() <= 14.0f);
	};

	if (m_vehicle.stage != EmpiresVehicleStage::NONE)
	{
		if (m_doorButton.button >= 0)
			finish("vehicle-busy", 5.0f);
		return false;
	}
	RCBotNavMeshProvider::DoorButton entry;
	if (m_doorButton.button < 0)
	{
		if (now < m_doorButton.next)
			return false;
		m_doorButton.next = now + 2.0f;
		if (!RCBotNavMeshProvider::FindDoorButton(team, origin, 3000.0f, entry))
			return false;
		std::pair<int, float>* claim = claimOf(entry.button);
		if (claim->first != userId && claim->second > now)
			return false;
		// Wall-mounted buttons sit on one side of a wall or pillar (as_escort control pillar
		// tunnel): probe around the button and prefer a stand whose ray hits the button face directly.
		const Vector offsets[] = {
			Vector(0, 0, 0), Vector(36, 0, 0), Vector(-36, 0, 0), Vector(0, 36, 0), Vector(0, -36, 0)
		};
		bool foundStand = false;
		bool bestDirect = false;
		float bestDist = useRange + 1.0f;
		Vector chosenStand(0, 0, 0);
		for (const Vector& offset : offsets)
		{
			Vector cand;
			RCBotNavMesh::Path path;
			if (!RCBotNavMesh::ClosestPointOnMesh(entry.origin + offset, 96.0f, cand))
				continue;
			if (RCBotNavMesh::BuildPath(origin, cand, path, this) != RCBotNavMesh::PathResult::SUCCESS ||
				path.points.empty())
				continue;
			const Vector& end = path.points.back();
			const float endDist = (end - entry.origin).Length2D();
			bool direct = false;
			if (endDist > useRange || !buttonClearFrom(end, entry.origin, entry.button, &direct))
				continue;
			if (!foundStand || (direct && !bestDirect) || (direct == bestDirect && endDist < bestDist))
			{
				foundStand = true;
				bestDirect = direct;
				bestDist = endDist;
				chosenStand = end;
			}
		}
		if (!foundStand)
		{
			m_doorButton.next = now + 10.0f;
			return false;
		}
		m_doorButton.stand = chosenStand;
		*claim = std::make_pair(userId, now + 95.0f);
		m_doorButton.button = entry.button;
		m_doorButton.door = entry.door;
		m_doorButton.origin = entry.origin;
		// A locked button may unlock on a map timer; wait at it for a while.
		m_doorButton.until = now + 90.0f;
		m_doorButton.lastUse = 0.0f;
		m_doorButton.moving = false;
		RCBOT_DIAG("[RCBOT2] door-button start userid=%d team=%d button=%d door=%d at=(%.0f %.0f %.0f) stand=(%.0f %.0f %.0f) dist=%.0f\n",
			userId, team, entry.button, entry.door, entry.origin.x, entry.origin.y, entry.origin.z,
			m_doorButton.stand.x, m_doorButton.stand.y, m_doorButton.stand.z, (entry.origin - origin).Length2D());
	}
	entry.button = m_doorButton.button;
	entry.door = m_doorButton.door;
	entry.origin = m_doorButton.origin;
	if (!RCBotNavMeshProvider::DoorButtonPressable(entry))
	{
		finish(m_doorButton.lastUse > 0.0f ? "door-moving" : "not-pressable", 5.0f);
		return false;
	}
	if (now > m_doorButton.until)
	{
		finish(m_doorButton.lastUse > 0.0f ? "pressed-no-effect" :
			RCBotNavMeshProvider::DoorButtonLocked(entry) ? "still-locked" : "timeout", 120.0f);
		return false;
	}

	const Vector button = m_doorButton.origin;
	if ((button - origin).Length2D() > useRange || !buttonClearFrom(origin, button, m_doorButton.button))
	{
		if (m_doorButton.moving && m_pSchedules->isEmpty())
		{
			// Navmesh arrival tolerance (64 HU) can finish the route just short of the stand
			// or around a pillar corner (as_escort control pillar tunnel): close in directly.
			const float standDist = (m_doorButton.stand - origin).Length2D();
			if (standDist > 14.0f && standDist < 120.0f)
			{
				setMoveTo(m_doorButton.stand);
				setLookVector(m_doorButton.stand);
				setLookAtTask(LOOK_VECTOR, 0.5f);
				return true;
			}
			// A stuck edge on a long walk clears the schedule; replan from here if still far.
			RCBotNavMesh::Path retryPath;
			if ((button - origin).Length2D() > 160.0f &&
				RCBotNavMesh::BuildPath(origin, m_doorButton.stand, retryPath, this) == RCBotNavMesh::PathResult::SUCCESS &&
				!retryPath.points.empty() && (retryPath.points.back() - button).Length2D() <= useRange &&
				requestNavigation(retryPath.points.back(), RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			{
				m_doorButton.stand = retryPath.points.back();
				return true;
			}
			finish("arrived-too-far", 30.0f);
			return false;
		}
		if (!m_doorButton.moving)
		{
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "door-button", 0.0f);
			m_pSchedules->freeMemory();
			if (!requestNavigation(m_doorButton.stand, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			{
				finish("no-navigation", 30.0f);
				return false;
			}
			m_doorButton.moving = true;
		}
		return true;
	}

	if (m_doorButton.moving)
	{
		cancelNavigationAttempt("door-button-arrived");
		m_pSchedules->freeMemory();
		m_doorButton.moving = false;
	}
	stopMoving();
	setLookVector(button);
	setLookAtTask(LOOK_VECTOR, 1.0f);
	if (RCBotNavMeshProvider::DoorButtonLocked(entry))
		return true;
	if (isFacing(button) && now - m_doorButton.lastUse > 1.5f)
	{
		// Held like the engineer crate use; a one-frame tap did nothing (19 presses, door stayed).
		m_pButtons->holdButton(IN_USE, 0.0f, 0.25f, 0.0f);
		m_doorButton.lastUse = now;
		const QAngle eyeAngles = CBotGlobals::playerAngles(m_pEdict);
		QAngle want;
		VectorAngles(button - getEyePosition(), want);
		RCBOT_DIAG("[RCBOT2] door-button press userid=%d button=%d door=%d bot=(%.0f %.0f %.0f) eye_dist=%.0f eye=(%.1f %.1f) want=(%.1f %.1f) lastcmd_buttons=0x%x\n",
			userId, m_doorButton.button, m_doorButton.door, origin.x, origin.y, origin.z,
			(button - getEyePosition()).Length(), eyeAngles.x, eyeAngles.y, want.x, want.y,
			m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetLastUserCommand().buttons : -1);
	}
	return true;
}

void EmpiresReleaseDoorButtonClaim(int userId)
{
	if (userId <= 0)
		return;
	for (auto& claim : s_doorButtonClaims)
		if (claim.second.first == userId)
			claim.second.second = 0.0f;
}

void EmpiresObjectiveLevelReset()
{
	for (int t = 0; t < 4; ++t)
	{
		for (int i = 0; i < EmpiresThreatMap::kMaxTeamTurretThreats; ++i)
			s_teamTurretThreats[t][i] = EmpiresThreatMap::TurretThreatEntry();
		RCBotNavMesh::SetTeamDangerCircles(t, nullptr, nullptr, 0);
	}
	for (EmpiresTankSpot::HumanSpottedVehicleTable& st : s_humanSpottedVehicles)
		st.Clear();
	s_doorButtonClaims.clear();
}
