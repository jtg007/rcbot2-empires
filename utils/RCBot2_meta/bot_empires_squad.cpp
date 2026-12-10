// Split from bot_empires.cpp: squad runtime shadow, membership, lead actuation,
// vacancy revive, human/bot SL follow, chat hooks, squad powers & squad goals.
#include "bot_empires.h"
#include "bot_empires_fire_line.h"
#include "bot_empires_goal_roam.h"
#include "bot_empires_tank_spot.h"
#include "bot_empires_barracks_execution.h"
#include "bot_empires_turret_plan.h"
#include "bot_empires_human_feel.h"
#include "bot_empires_skirmish_logic.h"
#include "bot_empires_sniper_logic.h"
#include "bot_empires_team_director.h"
#include "bot_empires_lawliet.h"
#include "bot_empires_binary.h"
#include "bot_empires_squad_join.h"
#include "bot_empires_squad_observation.h"
#include "bot_weapons.h"
#include "in_buttons.h"
#include "bot_buttons.h"

#include "bot_getprop.h"
#include "bot_cvars.h"
#include "bot_globals.h"
#include "bot_kv.h"
#include "bot_navigator.h"
#include "bot_navmesh_api.h"
#include "bot_empires_native_placement.h"
#include "bot_profile.h"
#include "bot_schedule.h"
#include "bot_waypoint.h"
#include "bot_waypoint_locations.h"
#include "bot_empires_telemetry.h"
#include "bot_empires_world_snapshot.h"
#include "bot_local_yielding.h"
#include "bot_empires_squad_runtime.h"
#include "bot_squad_spatial_movement.h"
#include "bot_commander_move_test_fixture.h"
#include "rcbot/logging.h"

#include "dt_send.h"
#include "server_class.h"
#include "const.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreorder"
#endif
#include "ientityinfo.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <cctype>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include "bot_empires_internal.h"
#include "bot_empires_threat_map.h"

extern IServerGameDLL* servergamedll;
extern IServerGameEnts* servergameents;
extern IServerTools* servertools;
void getGrenadeAngle(double v, double g, double desx, double desy,
	float* fa1, float* fa2);

extern int g_exitBlockSpawnUserId; // bot_empires_vehicle.cpp, test-only

#include "bot_empires_core_internal.h"

namespace
{
	void RecordEmpiresSquadRuntimeTelemetry(void* const context,
		const RCBotEmpiresSquadRuntime::Telemetry& telemetry)
	{
		CBot* bot = static_cast<CBot*>(context);
		if (bot != nullptr)
			EmpiresAnalysis::RecordSquadShadowEvent(bot, telemetry);
	}


// Production squad coordination is intentionally bounded to one shared
// waypoint goal per team/squad.  The game-owned membership tuple remains the
// authority; this state only coordinates normal fake clients after that tuple
// has been observed.  It is reset with the map lifecycle and never touches
// Commander or squad-power properties.
struct EmpiresSquadGoalState
{
	bool active = false;
	int team = -1;
	int squad = -1;
	int leaderUserId = -1;
	int waypoint = -1;
	Vector origin = vec3_origin;
	int generation = 0;
};

EmpiresSquadGoalState g_empireSquadGoals[2][64];

int empSquadTeamSlot(const int team)
{
	if (team == EMP_TEAM_NF)
		return 0;
	if (team == EMP_TEAM_BE)
		return 1;
	return -1;
}

EmpiresSquadGoalState* empSquadGoalState(const int team, const int squad)
{
	const int teamSlot = empSquadTeamSlot(team);
	if (teamSlot < 0 || squad <= 0 || squad >= 64)
		return nullptr;
	return &g_empireSquadGoals[teamSlot][squad];
}


} // namespace

void clearEmpiresSquadGoals()
{
	for (int teamSlot = 0; teamSlot < 2; ++teamSlot)
	{
		for (int squad = 0; squad < 64; ++squad)
			g_empireSquadGoals[teamSlot][squad] = EmpiresSquadGoalState();
	}
}


bool CBotEmpires::observeEmpiresSquadProbeOnce(const int targetUserId)
{
	using namespace RCBotEmpiresSquadObservation;

	if (engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr || logger == nullptr)
		return false;

	// Property reads are member helpers; any live normal Empires bot serves
	// as the reader. No state is written through it.
	CBotEmpires* reader = nullptr;
	int maxClients = gpGlobals->maxClients;
	const int configuredMaxClients = CBotGlobals::maxClients();
	if (configuredMaxClients > 0 && configuredMaxClients < maxClients)
		maxClients = configuredMaxClients;
	if (maxClients >= RCBOT_MAXPLAYERS)
		maxClients = RCBOT_MAXPLAYERS - 1;
	for (int index = 1; index <= maxClients; ++index)
	{
		edict_t* pCandidate = engine->PEntityOfEntIndex(index);
		if (pCandidate == nullptr || pCandidate->IsFree())
			continue;
		CBot* pBase = CBots::getBotPointer(pCandidate);
		if (pBase == nullptr)
			continue;
		reader = static_cast<CBotEmpires*>(pBase);
		break;
	}
	if (reader == nullptr)
		return false;

	int dumped = 0;
	for (int index = 1; index <= maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		if (pPlayer == nullptr || pPlayer->IsFree())
			continue;
		IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(pPlayer);
		if (pInfo == nullptr || !pInfo->IsConnected())
			continue;
		const int userId = engine->GetPlayerUserId(pPlayer);
		if (targetUserId >= 0 && userId != targetUserId)
			continue;

		const int team = pInfo->GetTeamIndex();
		const int health = pInfo->GetHealth();
		const bool alive = !pInfo->IsObserver() && !pInfo->IsDead() &&
			health > 0;

		int classId = -1;
		bool classDesired = false;
		bool classDesiredKnown = false;
		const char* classPropertyName = nullptr;
		const bool classKnown = reader->readEmpiresClass(pPlayer,
			classId, classDesired, classDesiredKnown, classPropertyName);

		SquadFieldObservation fields;
		fields.squadKnown = reader->readEmpiresEntityIntProperty(
			pPlayer, "m_iSquad", fields.squad);
		fields.positionKnown = reader->readEmpiresEntityIntProperty(
			pPlayer, "m_iSquadPosition", fields.position);
		fields.explicitLeaderKnown = reader->readEmpiresEntityBoolProperty(
			pPlayer, "m_bSquadLeader", fields.explicitLeader);
		int squadXp = -1;
		const bool squadXpKnown = reader->readEmpiresEntityIntProperty(
			pPlayer, "m_iEmpSquadXP", squadXp);

		const LeaderInterpretation leader = InterpretSquadLeader(fields);
		const bool aliveEngineer = IsAliveEngineer(classKnown, classId,
			alive);

		logger->Log(LogLevel::INFO,
			"Empires squad-observation userid=%d index=%d team=%d connected=1 alive=%d health=%d class_known=%d class=%d class_property=%s squad_known=%d squad=%d position_known=%d position=%d explicit_leader_known=%d explicit_leader=%d derived_is_leader=%d encoding_match=%d ambiguous=%d alive_engineer=%d xp_known=%d xp=%d squad_status=%s position_status=%s explicit_status=%s xp_status=%s source=dynamic-public-property read_only=1",
			userId, index, team, alive ? 1 : 0, health,
			classKnown ? 1 : 0, classId,
			classPropertyName != nullptr ? classPropertyName : "<unknown>",
			fields.squadKnown ? 1 : 0, fields.squad,
			fields.positionKnown ? 1 : 0, fields.position,
			fields.explicitLeaderKnown ? 1 : 0,
			fields.explicitLeader ? 1 : 0,
			leader.isLeader ? 1 : 0, leader.encodingMatch ? 1 : 0,
			leader.ambiguous ? 1 : 0, aliveEngineer ? 1 : 0,
			squadXpKnown ? 1 : 0, squadXp,
			fields.squadKnown ? "RESOLVED" : "NOT_FOUND",
			fields.positionKnown ? "RESOLVED" : "NOT_FOUND",
			fields.explicitLeaderKnown ? "RESOLVED" : "NOT_FOUND",
			squadXpKnown ? "RESOLVED" : "NOT_FOUND");
		++dumped;
	}

	logger->Log(LogLevel::INFO,
		"Empires squad-observation-summary dumped=%d target_userid=%d source=dynamic-public-property read_only=1",
		dumped, targetUserId);
	return dumped > 0;
}

namespace
{
RCBotEmpiresLeadActuation::LeadActuationRequest
	g_empiresLeadActuationRequest;
bool g_empiresLeadActuationActive = false;
RCBotEmpiresLeadActuation::LeadActuationStatus
	g_empiresLeadActuationLastResult =
	RCBotEmpiresLeadActuation::LeadActuationStatus::NOT_REQUESTED;
float g_empiresLeadActuationSubmitTime = 0.0f;

CBotEmpires* leadActuationReader(int maxClients)
{
	for (int index = 1; index <= maxClients; ++index)
	{
		edict_t* pCandidate = engine->PEntityOfEntIndex(index);
		if (pCandidate == nullptr || pCandidate->IsFree())
			continue;
		CBot* pBase = CBots::getBotPointer(pCandidate);
		if (pBase == nullptr)
			continue;
		return static_cast<CBotEmpires*>(pBase);
	}
	return nullptr;
}
} // namespace

bool CBotEmpires::readLeadActuationParty(CBotEmpires* reader,
	RCBotEmpiresLeadActuation::LeadActuationParty& party)
{
	using namespace RCBotEmpiresLeadActuation;
	edict_t* pEdict = CBotGlobals::playerByUserId(
		party.identity.userId);
	if (pEdict == nullptr || pEdict->IsFree())
		return false;
	IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(pEdict);
	if (pInfo == nullptr || !pInfo->IsConnected() || pInfo->IsHLTV() ||
		!RCBotEmpiresVacancyRevive::IsEmpiresPlayTeam(pInfo->GetTeamIndex()))
		return false;
	party.connected = true;
	party.team = pInfo->GetTeamIndex();
	party.identity.entIndex = engine->IndexOfEdict(pEdict);
	int squad = -1;
	int position = -1;
	int squadXp = -1;
	party.squad = reader->readEmpiresEntityIntProperty(pEdict,
		"m_iSquad", squad) ? squad : -1;
	party.positionKnown = reader->readEmpiresEntityIntProperty(
		pEdict, "m_iSquadPosition", position);
	party.position = party.positionKnown ? position : -1;
	party.squadXpKnown = reader->readEmpiresEntityIntProperty(
		pEdict, "m_iEmpSquadXP", squadXp);
	party.squadXp = party.squadXpKnown ? squadXp : -1;
	return true;
}

bool CBotEmpires::requestEmpiresSquadLeadActuation(const int issuerUserId,
	const int targetUserId, const int contextGeneration)
{
	using namespace RCBotEmpiresLeadActuation;

	if (engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr || logger == nullptr || helpers == nullptr)
		return false;

	int maxClients = gpGlobals->maxClients;
	const int configuredMaxClients = CBotGlobals::maxClients();
	if (configuredMaxClients > 0 && configuredMaxClients < maxClients)
		maxClients = configuredMaxClients;
	if (maxClients >= RCBOT_MAXPLAYERS)
		maxClients = RCBOT_MAXPLAYERS - 1;

	CBotEmpires* reader = leadActuationReader(maxClients);
	if (reader == nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=rejected reason=no-reader-bot issuer_userid=%d target_userid=%d",
			issuerUserId, targetUserId);
		return false;
	}

	LeadActuationRequest request;
	request.issuer.identity.userId = issuerUserId;
	request.target.identity.userId = targetUserId;
	request.contextGeneration = contextGeneration;
	if (!readLeadActuationParty(reader, request.issuer) ||
		!readLeadActuationParty(reader, request.target))
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=rejected reason=unresolved-party issuer_userid=%d target_userid=%d",
			issuerUserId, targetUserId);
		return false;
	}

	LeadActuationRejectReason reason = LeadActuationRejectReason::NONE;
	if (!ValidateLeadActuationParties(request.issuer, request.target,
		reason))
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=rejected reason=%s issuer_userid=%d issuer_index=%d issuer_squad=%d issuer_position=%d target_userid=%d target_index=%d target_squad=%d target_position=%d",
			LeadActuationRejectReasonName(reason),
			request.issuer.identity.userId,
			request.issuer.identity.entIndex, request.issuer.squad,
			request.issuer.position, request.target.identity.userId,
			request.target.identity.entIndex, request.target.squad,
			request.target.position);
		return false;
	}

	// A newer request supersedes a still-pending one; the old request is
	// never retried silently.
	if (g_empiresLeadActuationActive)
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=superseded previous_issuer_userid=%d previous_target_userid=%d",
			g_empiresLeadActuationRequest.issuer.identity.userId,
			g_empiresLeadActuationRequest.target.identity.userId);
	}

	char command[64] = {};
	snprintf(command, sizeof(command), "emp_make_lead %d\n",
		request.target.identity.entIndex);
	edict_t* pIssuerEdict = CBotGlobals::playerByUserId(issuerUserId);
	if (pIssuerEdict == nullptr || pIssuerEdict->IsFree())
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=rejected reason=issuer-edict-lost issuer_userid=%d",
			issuerUserId);
		return false;
	}
	if (!EmpiresDispatchServerClientCommand(pIssuerEdict, command))
	{
		RCBOT_DIAG("[RCBOT2] squad-lead-actuation dispatch-failed issuer=%d target=%d cmd=%s\n",
			issuerUserId, targetUserId, command);
		return false;
	}

	request.status = LeadActuationStatus::REQUESTED;
	g_empiresLeadActuationRequest = request;
	g_empiresLeadActuationActive = true;
	g_empiresLeadActuationSubmitTime = gpGlobals->curtime;
	logger->Log(LogLevel::INFO,
		"Empires squad-lead-actuation=requested issuer_userid=%d issuer_index=%d issuer_position=%d target_userid=%d target_index=%d target_position=%d squad=%d xp=%d command=%s source=production-client-command",
		request.issuer.identity.userId,
		request.issuer.identity.entIndex, request.issuer.position,
		request.target.identity.userId,
		request.target.identity.entIndex, request.target.position,
		request.issuer.squad, request.issuer.squadXp, command);
	return true;
}

RCBotEmpiresLeadActuation::LeadActuationStatus
	CBotEmpires::pollEmpiresSquadLeadActuation()
{
	using namespace RCBotEmpiresLeadActuation;

	if (g_empiresLeadActuationActive && gpGlobals != nullptr)
	{
		const float elapsed = gpGlobals->curtime - g_empiresLeadActuationSubmitTime;
		if (elapsed > 6.0f || elapsed < -0.1f)
		{
			g_empiresLeadActuationActive = false;
			g_empiresLeadActuationLastResult = LeadActuationStatus::FAILED;
			RCBOT_DIAG("[RCBOT2] squad-lead-actuation timeout issuer=%d target=%d elapsed=%.1f\n",
				g_empiresLeadActuationRequest.issuer.identity.userId,
				g_empiresLeadActuationRequest.target.identity.userId, elapsed);
		}
	}
	if (!g_empiresLeadActuationActive)
		return g_empiresLeadActuationLastResult;
	if (engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr || logger == nullptr)
		return LeadActuationStatus::REQUESTED;

	int maxClients = gpGlobals->maxClients;
	const int configuredMaxClients = CBotGlobals::maxClients();
	if (configuredMaxClients > 0 && configuredMaxClients < maxClients)
		maxClients = configuredMaxClients;
	if (maxClients >= RCBOT_MAXPLAYERS)
		maxClients = RCBOT_MAXPLAYERS - 1;

	CBotEmpires* reader = leadActuationReader(maxClients);
	if (reader == nullptr)
		return LeadActuationStatus::REQUESTED;

	const LeadActuationRequest& request = g_empiresLeadActuationRequest;
	LeadActuationParty issuerNow;
	LeadActuationParty targetNow;
	issuerNow.identity.userId = request.issuer.identity.userId;
	targetNow.identity.userId = request.target.identity.userId;
	readLeadActuationParty(reader, issuerNow);
	readLeadActuationParty(reader, targetNow);

	// The live entity index is re-resolved on every poll and never cached
	// across disconnect/reconnect: a missing party reads back disconnected
	// and invalidates the request below.
	if (IsLeadActuationRequestStale(request, issuerNow, targetNow,
		request.contextGeneration))
	{
		g_empiresLeadActuationActive = false;
		g_empiresLeadActuationLastResult =
			LeadActuationStatus::INVALIDATED;
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=invalidated issuer_userid=%d issuer_connected=%d issuer_squad=%d target_userid=%d target_connected=%d target_squad=%d",
			request.issuer.identity.userId,
			issuerNow.connected ? 1 : 0, issuerNow.squad,
			request.target.identity.userId,
			targetNow.connected ? 1 : 0, targetNow.squad);
		return LeadActuationStatus::INVALIDATED;
	}

	const LeadActuationStatus result = PollLeadActuationRequest(
		request, issuerNow, targetNow,
		gpGlobals->curtime - g_empiresLeadActuationSubmitTime);
	if (result == LeadActuationStatus::CONFIRMED ||
		result == LeadActuationStatus::FAILED)
	{
		g_empiresLeadActuationActive = false;
		g_empiresLeadActuationLastResult = result;
		RCBOT_DIAG("[RCBOT2] squad-lead-actuation result=%s issuer=%d(idx=%d,pos=%d) target=%d(idx=%d,pos=%d) squad=%d\n",
			LeadActuationStatusName(result),
			request.issuer.identity.userId, issuerNow.identity.entIndex, issuerNow.position,
			request.target.identity.userId, targetNow.identity.entIndex, targetNow.position,
			request.issuer.squad);
	}
	logger->Log(LogLevel::INFO,
		"Empires squad-lead-actuation=%s issuer_userid=%d issuer_position=%d target_userid=%d target_position=%d squad=%d xp_issuer=%d xp_target=%d source=public-sendprop",
		LeadActuationStatusName(result),
		request.issuer.identity.userId, issuerNow.position,
		request.target.identity.userId, targetNow.position,
		request.issuer.squad, issuerNow.squadXp, targetNow.squadXp);
	return result;
}

namespace
{
// Bounded death-vacancy Engineer Mass Revive transaction. One static
// slot: a second squad's vacancy waits until the active one terminates.
// intimacies with the actuation primitive are sequential (promote, then
// much later restore), never concurrent.
struct VacancyReviveTransaction
{
	bool active = false;
	int team = -1;
	int squad = -1;
	int generation = -1;
	int originalLeaderUserId = -1;
	int engineerUserId = -1;
	int originalLeaderPosition = -1;
	int engineerPosition = -1;
	// Death epoch of the original leader at transaction start: the
	// consumed-vacancy identity. Constant for one standing death,
	// advanced by the leader's respawn, so a later death re-opens.
	unsigned long long leaderLifeEpoch = 0;
	// Membership fingerprint: sorted (userid, position) pairs. A userid
	// set change is churn; a position change alone only voids exactness.
	std::vector<std::int64_t> fingerprint;
	int expectedReviveCount = 0;
	int requiredCost = 0;
	int balanceBefore = -1;
	RCBotEmpiresVacancyRevive::VacancyPhase phase =
		RCBotEmpiresVacancyRevive::VacancyPhase::IDLE;
	bool reviveIssued = false;
	int reviveVerifyPasses = 0;
	int reviveBalanceBefore = -1;
	std::vector<int> reviveDeadBefore;
	int reviveBalanceAfter = -1;
	int revivedCount = 0;
	bool restoreIssued = false;
	float reviveSettledTime = -1.0f;
	bool restoreDeferredLogged = false;
};

VacancyReviveTransaction g_vacancyTransaction;

// Consumed vacancy identities: one intervention per distinct leader
// death epoch. Keyed by (team, squad, original leader, that leader's
// life epoch), never by squad-goal generation alone.
RCBotEmpiresVacancyRevive::VacancyConsumedIdentities
	g_vacancyConsumedIdentities;
// Last blocked-identity report, so a standing consumed vacancy does
// not log every think.
RCBotEmpiresVacancyRevive::VacancyIdentity g_vacancyLastBlocked;
bool g_vacancyLastBlockedValid = false;

std::int64_t VacancyFingerprintEntry(const int userId, const int position)
{
	return (static_cast<std::int64_t>(userId) << 32) |
		static_cast<std::uint32_t>(position);
}

bool VacancySameUserIds(const std::vector<std::int64_t>& fingerprint,
	const std::vector<RCBotEmpiresVacancyRevive::VacancyMember>& members)
{
	std::vector<int> current;
	for (std::vector<RCBotEmpiresVacancyRevive::VacancyMember>::
		const_iterator it = members.begin(); it != members.end();
		++it)
		current.push_back(it->userId);
	std::sort(current.begin(), current.end());
	if (current.size() != fingerprint.size())
		return false;
	for (std::vector<int>::size_type i = 0; i < current.size(); ++i)
	{
		if (static_cast<int>(fingerprint[i] >> 32) != current[i])
			return false;
	}
	return true;
}
} // namespace

void CBotEmpires::updateEmpiresVacancyReviveIntervention()
{
	using namespace RCBotEmpiresVacancyRevive;
	using namespace RCBotEmpiresLeadActuation;

	if (!rcbot_empires_vacancy_revive.GetBool())
		return;
	if (m_pEdict == nullptr || m_pPlayerInfo == nullptr ||
		engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr || helpers == nullptr || logger == nullptr)
		return;
	// Only a living connected fake client drives. Dead bots never drive;
	// the dead original leader is still the promotion *issuer* later.
	if (!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsObserver() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0)
		return;
	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	int ownSquad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", ownSquad) ||
		ownSquad <= 0)
		return;

	int maxClients = gpGlobals->maxClients;
	const int configuredMaxClients = CBotGlobals::maxClients();
	if (configuredMaxClients > 0 && configuredMaxClients < maxClients)
		maxClients = configuredMaxClients;
	if (maxClients >= RCBOT_MAXPLAYERS)
		maxClients = RCBOT_MAXPLAYERS - 1;

	// Snapshot every connected same-squad member through public state.
	std::vector<VacancyMember> members;
	int balance = -1;
	bool balanceKnown = false;
	for (int index = 1; index <= maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		if (pPlayer == nullptr || pPlayer->IsFree())
			continue;
		IPlayerInfo* pInfo =
			playerinfomanager->GetPlayerInfo(pPlayer);
		if (pInfo == nullptr)
			continue;
		int memberSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad",
			memberSquad) ||
			!IsReadableSquadMember(pInfo->IsConnected(), pInfo->IsHLTV(),
				pInfo->GetTeamIndex(), team, memberSquad, ownSquad,
				pInfo->IsObserver()))
			continue;
		VacancyMember member;
		member.userId = engine->GetPlayerUserId(pPlayer);
		if (member.userId <= 0)
			continue;
		member.team = team;
		member.squad = memberSquad;
		member.connected = true;
		int position = -1;
		member.positionKnown = readEmpiresEntityIntProperty(
			pPlayer, "m_iSquadPosition", position);
		member.position = member.positionKnown ? position : -1;
		const int health = pInfo->GetHealth();
		member.alive = IsSquadMemberAlive(pInfo->IsConnected(),
			pInfo->IsObserver(), pInfo->IsDead(), health,
			EmpiresPlayerLifeStateDead(pPlayer));
		int classId = -1;
		bool classDesired = false;
		bool classDesiredKnown = false;
		const char* propertyName = nullptr;
		member.isEngineer = readEmpiresClass(pPlayer, classId,
			classDesired, classDesiredKnown, propertyName) &&
			classId == EMP_CLASS_ENGINEER;
		CBot* pMemberBase = CBots::getBotPointer(pPlayer);
		member.controlled = !EmpiresIsHuman(pPlayer) && pMemberBase != nullptr;
		int memberXp = -1;
		if (readEmpiresEntityIntProperty(pPlayer, "m_iEmpSquadXP",
			memberXp) && !balanceKnown)
		{
			balance = memberXp;
			balanceKnown = true;
		}
		members.push_back(member);
	}

	// Driver election: exactly the lowest userid among living connected
	// controlled members acts, so concurrent drivers can never double
	// issue the single promotion or the single Revive.
	int lowestLiving = -1;
	for (std::vector<VacancyMember>::const_iterator it = members.begin();
		it != members.end(); ++it)
	{
		if (!it->connected || !it->controlled || !it->alive)
			continue;
		if (lowestLiving < 0 || it->userId < lowestLiving)
			lowestLiving = it->userId;
	}
	const int ownUserId = engine->GetPlayerUserId(m_pEdict);
	if (!IsVacancyReviveDriver(ownUserId, lowestLiving))
		return;

	VacancyReviveTransaction& transaction = g_vacancyTransaction;
	if (transaction.active && (transaction.team != team ||
		transaction.squad != ownSquad))
		return;

	if (!transaction.active)
	{
		const VacancyEvaluation evaluation = EvaluateVacancyRevive(
			members, team, ownSquad, balanceKnown, balance);
		if (evaluation.eligibility != VacancyEligibility::ELIGIBLE)
			return;
		const int generation = m_squad.goalGeneration;
		// Vacancy epoch: the dead original leader's own life
		// generation. Constant while they stay dead, advanced by
		// their respawn, so a later death is a NEW vacancy even
		// when the squad-goal generation never moved (notably the
		// steady -1 of goal-less squads). Squad-goal generation
		// stays transaction context only, never the consumed key.
		unsigned long long leaderLifeEpoch = 0;
		edict_t* pLeaderEdict = CBotGlobals::playerByUserId(
			evaluation.originalLeaderUserId);
		if (pLeaderEdict != nullptr && !pLeaderEdict->IsFree())
		{
			CBot* pLeaderBot =
				CBots::getBotPointer(pLeaderEdict);
			if (pLeaderBot != nullptr)
			{
				leaderLifeEpoch =
					pLeaderBot->getRecoveryLifeGeneration();
			}
		}
		if (leaderLifeEpoch == 0)
			return;
		VacancyIdentity identity;
		identity.team = team;
		identity.squad = ownSquad;
		identity.originalLeaderUserId =
			evaluation.originalLeaderUserId;
		identity.leaderLifeEpoch = leaderLifeEpoch;
		if (g_vacancyConsumedIdentities.IsConsumed(identity))
		{
			if (!g_vacancyLastBlockedValid ||
				!SameVacancyIdentity(g_vacancyLastBlocked,
				identity))
			{
				g_vacancyLastBlocked = identity;
				g_vacancyLastBlockedValid = true;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=blocked-consumed team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=same-vacancy-already-attempted",
					team, ownSquad, generation,
					identity.leaderLifeEpoch,
					evaluation.originalLeaderUserId,
					evaluation.engineerUserId,
					evaluation.expectedReviveCount,
					evaluation.requiredCost,
					evaluation.balanceBefore);
			}
			return;
		}
		// Start consumes the vacancy identity even if the run later
		// aborts.
		g_vacancyConsumedIdentities.Consume(identity);
		transaction = VacancyReviveTransaction();
		transaction.active = true;
		transaction.team = team;
		transaction.squad = ownSquad;
		transaction.generation = generation;
		transaction.leaderLifeEpoch = leaderLifeEpoch;
		transaction.originalLeaderUserId =
			evaluation.originalLeaderUserId;
		transaction.engineerUserId = evaluation.engineerUserId;
		transaction.engineerPosition = evaluation.engineerPosition;
		for (std::vector<VacancyMember>::const_iterator it =
			members.begin(); it != members.end(); ++it)
		{
			if (it->userId == evaluation.originalLeaderUserId)
				transaction.originalLeaderPosition = it->position;
			transaction.fingerprint.push_back(
				VacancyFingerprintEntry(it->userId, it->position));
		}
		std::sort(transaction.fingerprint.begin(),
			transaction.fingerprint.end());
		transaction.expectedReviveCount =
			evaluation.expectedReviveCount;
		transaction.requiredCost = evaluation.requiredCost;
		transaction.balanceBefore = evaluation.balanceBefore;
		transaction.phase = VacancyPhase::PROMOTING;
		logger->Log(LogLevel::INFO,
			"Empires vacancy-revive event=started team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=eligible",
			team, ownSquad, generation,
			transaction.leaderLifeEpoch,
			transaction.originalLeaderUserId,
			transaction.engineerUserId,
			transaction.expectedReviveCount,
			transaction.requiredCost, transaction.balanceBefore);
		if (!requestEmpiresSquadLeadActuation(
			transaction.originalLeaderUserId,
			transaction.engineerUserId))
		{
			transaction.phase = VacancyPhase::ABORTED;
			transaction.active = false;
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=promotion-rejected",
				team, ownSquad, generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore);
		}
		else
		{
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=promotion-requested team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=primitive-submitted",
				team, ownSquad, generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore);
		}
		return;
	}

	if (transaction.phase == VacancyPhase::PROMOTING)
	{
		const LeadActuationStatus status =
			pollEmpiresSquadLeadActuation();
		if (status == LeadActuationStatus::REQUESTED)
			return;
		if (status != LeadActuationStatus::CONFIRMED)
		{
			transaction.phase = VacancyPhase::ABORTED;
			transaction.active = false;
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=promotion-%s",
				transaction.team, transaction.squad,
				transaction.generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore,
				LeadActuationStatusName(status));
			return;
		}
		if (!VacancySameUserIds(transaction.fingerprint, members))
		{
			transaction.phase = VacancyPhase::ABORTED;
			transaction.active = false;
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=membership-churn-after-promotion",
				transaction.team, transaction.squad,
				transaction.generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore);
			return;
		}
		transaction.phase = PhaseAfterPromotion(true);
		logger->Log(LogLevel::INFO,
			"Empires vacancy-revive event=promotion-confirmed team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=readback-swap",
			transaction.team, transaction.squad,
			transaction.generation,
			transaction.originalLeaderUserId,
			transaction.engineerUserId,
			transaction.expectedReviveCount,
			transaction.requiredCost, transaction.balanceBefore);
		return;
	}

	if (transaction.phase == VacancyPhase::REVIVING)
	{
		if (!transaction.reviveIssued)
		{
			if (!VacancySameUserIds(transaction.fingerprint,
				members))
			{
				transaction.phase = VacancyPhase::ABORTED;
				transaction.active = false;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=membership-churn-before-revive",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore);
				return;
			}
			bool engineerAlive = false;
			bool engineerAtZero = false;
			int actualDead = 0;
			for (std::vector<VacancyMember>::const_iterator it =
				members.begin(); it != members.end(); ++it)
			{
				if (it->userId == transaction.engineerUserId)
				{
					engineerAlive = it->alive;
					engineerAtZero = it->positionKnown &&
						it->position == 0;
				}
				else if (!it->alive)
					++actualDead;
			}
			if (!ShouldSpendRevive(engineerAlive, engineerAtZero,
				actualDead, balanceKnown, balance))
			{
				transaction.phase = VacancyPhase::RESTORING;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=revive-skipped team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=actual-state-no-spend",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore, balance);
				return;
			}
			edict_t* pEngineerEdict = CBotGlobals::playerByUserId(
				transaction.engineerUserId);
			IPlayerInfo* pEngineerInfo =
				pEngineerEdict != nullptr ?
				playerinfomanager->GetPlayerInfo(
				pEngineerEdict) : nullptr;
			if (pEngineerEdict == nullptr ||
				pEngineerEdict->IsFree() || pEngineerInfo == nullptr ||
				!pEngineerInfo->IsConnected() ||
				pEngineerInfo->IsObserver() || pEngineerInfo->IsDead() ||
				pEngineerInfo->GetHealth() <= 0)
			{
				transaction.phase = VacancyPhase::ABORTED;
				transaction.active = false;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=engineer-unavailable-at-activation",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore);
				return;
			}
			transaction.reviveDeadBefore.clear();
			for (std::vector<VacancyMember>::const_iterator it =
				members.begin(); it != members.end(); ++it)
			{
				if (!it->alive && it->userId !=
					transaction.engineerUserId)
					transaction.reviveDeadBefore.push_back(
						it->userId);
			}
			transaction.reviveBalanceBefore = balance;
			transaction.reviveIssued = true;
			transaction.reviveVerifyPasses = 0;
			helpers->ClientCommand(pEngineerEdict,
				"emp_menu_command 48 1\n");
			RCBOT_DIAG("[RCBOT2] %s event=requested team=%d squad=%d eng=%d expected=%d cost=%d balance=%d\n",
				SquadReviveLogTag(), transaction.team, transaction.squad,
				transaction.engineerUserId, transaction.expectedReviveCount,
				transaction.requiredCost, transaction.balanceBefore);
			logger->Log(LogLevel::INFO,
				"Empires %s vacancy-revive event=revive-requested team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=single-activation",
				SquadReviveLogTag(),
				transaction.team, transaction.squad,
				transaction.generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore);
			return;
		}
		int nowAlive = 0;
		for (std::vector<int>::const_iterator it =
			transaction.reviveDeadBefore.begin();
			it != transaction.reviveDeadBefore.end(); ++it)
		{
			for (std::vector<VacancyMember>::const_iterator member =
				members.begin(); member != members.end();
				++member)
			{
				if (member->userId == *it && member->alive)
					++nowAlive;
			}
		}
		transaction.revivedCount = nowAlive;
		const int expectedSpend = ReviveCostForTargets(
			static_cast<int>(transaction.reviveDeadBefore.size()));
		if (balanceKnown)
			transaction.reviveBalanceAfter = balance;
		const bool fullSuccess = balanceKnown &&
			transaction.reviveBalanceAfter >= 0 &&
			transaction.reviveBalanceBefore -
			transaction.reviveBalanceAfter == expectedSpend &&
			nowAlive == static_cast<int>(
			transaction.reviveDeadBefore.size());
		const bool partialSpend = !fullSuccess && balanceKnown &&
			transaction.reviveBalanceAfter >= 0 &&
			transaction.reviveBalanceBefore >
			transaction.reviveBalanceAfter;
		++transaction.reviveVerifyPasses;
		if (!fullSuccess && !partialSpend &&
			transaction.reviveVerifyPasses <
			kVacancyReviveVerifyPasses)
			return;
		transaction.phase = VacancyPhase::RESTORING;
		if (fullSuccess || partialSpend)
			transaction.reviveSettledTime = gpGlobals->curtime;
		RCBOT_DIAG("[RCBOT2] %s event=%s team=%d squad=%d eng=%d revived=%d balance_before=%d balance_after=%d\n",
			SquadReviveLogTag(),
			fullSuccess ? "verified" : (partialSpend ? "partial" : "failed"),
			transaction.team, transaction.squad, transaction.engineerUserId,
			nowAlive, transaction.reviveBalanceBefore, transaction.reviveBalanceAfter);
		logger->Log(LogLevel::INFO,
			"Empires %s vacancy-revive event=revive-%s team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=revived=%d",
			SquadReviveLogTag(),
			fullSuccess ? "verified" :
			(partialSpend ? "partial" : "failed"),
			transaction.team, transaction.squad,
			transaction.generation,
			transaction.originalLeaderUserId,
			transaction.engineerUserId,
			transaction.expectedReviveCount,
			transaction.requiredCost,
			transaction.reviveBalanceBefore,
			transaction.reviveBalanceAfter, nowAlive);
		return;
	}

	if (transaction.phase == VacancyPhase::RESTORING)
	{
		if (!transaction.restoreIssued)
		{
			// The Revive activation closed the Engineer's native
			// client-command flood gate; submitting restore inside
			// it would be silently eaten. Wait for the verified
			// 2.0s gate plus margin instead of spending the single
			// restoration attempt into the void.
			if (!RestoreGateOpen(gpGlobals->curtime,
				transaction.reviveSettledTime))
			{
				if (!transaction.restoreDeferredLogged)
				{
					transaction.restoreDeferredLogged = true;
					logger->Log(LogLevel::INFO,
						"Empires vacancy-revive event=restoration-deferred team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=flood-gate",
						transaction.team, transaction.squad,
						transaction.generation,
						transaction.originalLeaderUserId,
						transaction.engineerUserId,
						transaction.expectedReviveCount,
						transaction.requiredCost,
						transaction.balanceBefore,
						transaction.reviveBalanceAfter);
				}
				return;
			}
			bool originalAlive = false;
			for (std::vector<VacancyMember>::const_iterator it =
				members.begin(); it != members.end(); ++it)
			{
				if (it->userId ==
					transaction.originalLeaderUserId &&
					it->connected && it->alive &&
					it->squad == transaction.squad)
					originalAlive = true;
			}
			if (!originalAlive)
			{
				transaction.phase = VacancyPhase::COMPLETE;
				transaction.active = false;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=complete team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=engineer-remains-leader",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.leaderLifeEpoch,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore,
					transaction.reviveBalanceAfter);
				return;
			}
			if (!requestEmpiresSquadLeadActuation(
				transaction.engineerUserId,
				transaction.originalLeaderUserId))
			{
				transaction.phase = VacancyPhase::COMPLETE;
				transaction.active = false;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=complete team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=restore-invalid-leave-living-leader",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.leaderLifeEpoch,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore,
					transaction.reviveBalanceAfter);
				return;
			}
			transaction.restoreIssued = true;
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=restoration-requested team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=explicit-restore",
				transaction.team, transaction.squad,
				transaction.generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost, transaction.balanceBefore,
				transaction.reviveBalanceAfter);
			return;
		}
		const LeadActuationStatus status =
			pollEmpiresSquadLeadActuation();
		if (status == LeadActuationStatus::REQUESTED)
			return;
		transaction.phase = VacancyPhase::COMPLETE;
		transaction.active = false;
		logger->Log(LogLevel::INFO,
			"Empires vacancy-revive event=complete team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=restore-%s",
			transaction.team, transaction.squad,
			transaction.generation,
			transaction.leaderLifeEpoch,
			transaction.originalLeaderUserId,
			transaction.engineerUserId,
			transaction.expectedReviveCount,
			transaction.requiredCost, transaction.balanceBefore,
			transaction.reviveBalanceAfter,
			status == LeadActuationStatus::CONFIRMED ?
			"confirmed" : "failed-leave-living-leader");
		return;
	}
}

void CBotEmpires::observeEmpiresSquadRuntimeShadow()
{
	if (m_pEdict == nullptr ||
		m_pPlayerInfo == nullptr || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsObserver())
		return;

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;

	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) ||
		squad <= 0 || squad > static_cast<int>(
			RCBotEmpiresSquadRuntime::Adapter::kMaxSquadsPerTeam))
		return;

	RCBotEmpiresSquadRuntime::Input input;
	input.team = team;
	input.squadId = static_cast<RCBotOrder::RecipientId>(squad);
	input.now = gpGlobals->curtime;
	bool parentSeen = false;
	bool parentConsistent = true;
	Vector parentTarget = vec3_origin;

	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotPlayer& p : snap.players)
		{
			if (p.team != team || p.squad != squad)
				continue;
			RCBotEmpiresSquadRuntime::MemberObservation observation;
			observation.human = !p.fake;
			observation.state.memberId = p.userId > 0 ?
				static_cast<RCBotOrder::RecipientId>(p.userId) :
				static_cast<RCBotOrder::RecipientId>(100000 + p.clientIndex);
			observation.state.connected = p.connected;
			observation.state.alive = p.alive;
			observation.state.eligible = p.alive && p.fake;
			observation.state.isLeader = p.squadPosition == 0;
			observation.state.squadPosition = p.squadPosition;
			observation.state.origin = { p.origin.x, p.origin.y, p.origin.z };
			observation.state.velocity = { p.velocity.x, p.velocity.y, p.velocity.z };
			if (!p.connected || (!RCBotEmpiresVacancyRevive::IsEmpiresPlayTeam(p.team) && p.observer))
				observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::DISCONNECTED;
			else if (!p.alive)
				observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::DEAD;
			else
				observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::ACTIVE;
			input.members.push_back(observation);

			if (p.commandTypeKnown && p.commandLocationKnown &&
				p.commandType == kEmpiresCommanderMoveType)
			{
				if (!parentSeen)
				{
					parentSeen = true;
					parentTarget = p.commandLocation;
				}
				else if ((parentTarget - p.commandLocation).LengthSqr() > 1.0f)
					parentConsistent = false;
			}
		}
	}
	else for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr ||
			pInfo->GetTeamIndex() != team)
			continue;

		int observedSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad", observedSquad) ||
			observedSquad != squad)
			continue;

		int position = -1;
		(void)readEmpiresEntityIntProperty(pPlayer, "m_iSquadPosition", position);
		const int userId = engine->GetPlayerUserId(pPlayer);
		RCBotEmpiresSquadRuntime::MemberObservation observation;
		observation.human = !pInfo->IsFakeClient();
		observation.state.memberId = userId > 0 ?
			static_cast<RCBotOrder::RecipientId>(userId) :
			static_cast<RCBotOrder::RecipientId>(100000 + index);
		observation.state.connected = pInfo->IsConnected();
		observation.state.alive = observation.state.connected &&
			!pInfo->IsObserver() && !pInfo->IsDead() && pInfo->GetHealth() > 0;
		observation.state.eligible = observation.state.alive &&
			pInfo->IsFakeClient();
		observation.state.isLeader = position == 0;
		observation.state.squadPosition = position;
		const Vector origin = pInfo->GetAbsOrigin();
		const Vector entityOrigin = CBotGlobals::entityOrigin(pPlayer);
		const Vector observedOrigin = origin.IsValid() ? origin : entityOrigin;
		observation.state.origin = {
			observedOrigin.x, observedOrigin.y, observedOrigin.z };
		const Vector velocity = CBotGlobals::getVelocity(pPlayer);
		const Vector observedVelocity = velocity.IsValid() ? velocity : vec3_origin;
		observation.state.velocity = {
			observedVelocity.x, observedVelocity.y, observedVelocity.z };
		if (!observation.state.connected ||
			(!RCBotEmpiresVacancyRevive::IsEmpiresPlayTeam(pInfo->GetTeamIndex()) && pInfo->IsObserver()))
			observation.state.lifecycle =
				RCBotSquadDecision::MemberLifecycle::DISCONNECTED;
		else if (!observation.state.alive)
			observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::DEAD;
		else
			observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::ACTIVE;
		input.members.push_back(observation);

		int commandType = 0;
		Vector commandTarget = vec3_origin;
		const bool commandKnown = readEmpiresEntityIntProperty(
			pPlayer, "m_iCommandType", commandType);
		const bool targetKnown = readEmpiresEntityVectorProperty(
			pPlayer, "m_vCommandLocation", commandTarget);
		if (commandKnown && targetKnown && commandType == kEmpiresCommanderMoveType)
		{
			if (!parentSeen)
			{
				parentSeen = true;
				parentTarget = commandTarget;
			}
			else if ((parentTarget - commandTarget).LengthSqr() > 1.0f)
				parentConsistent = false;
		}
	}

	// Keep the normal SendProp observation as a fallback, but prefer a current
	// accepted Phase-10.6 SQUAD parent when its team-scoped recipient matches the
	// live membership being observed. This carries the actual Order Protocol key
	// into the shadow decision without dispatching movement or changing SendProps.
	input.parentOrder.present = parentSeen && parentConsistent;
	if (input.parentOrder.present)
	{
		input.parentOrder.fromSquadLeader = EmpiresOrderIsFromSquadLeader(m_pEdict);
		input.parentOrder.target = {
			parentTarget.x, parentTarget.y, parentTarget.z };
		// Empires does not expose the protocol deadline as a SendProp.  Zero is
		// the neutral observed value; the order identity is derived by the
		// adapter only when no protocol key is available.
		input.parentOrder.deadline = 0.0;
		input.parentOrder.orderState = RCBotOrder::OrderState::EXECUTING;
	}
	const RCBotOrder::OrderRecord protocolParent =
		g_empireSquadMoveRecipient.ParentSnapshot();
	const RCBotOrder::RecipientId scopedSquadId =
		RCBotCommanderMoveTestFixture::TeamScopedSquadId(team,
			static_cast<RCBotOrder::RecipientId>(squad));
	const bool ownsCurrentParent =
		g_empireSquadMoveRecipient.HasActiveParent() && protocolParent.valid &&
		protocolParent.recipient.kind == RCBotOrder::RecipientKind::SQUAD &&
		protocolParent.recipient.id == scopedSquadId;
	if (ownsCurrentParent)
	{
		input.parentOrder.present = true;
		input.parentOrder.parentOrder = {
			protocolParent.orderId, protocolParent.generation };
		input.parentOrder.target = protocolParent.target;
		input.parentOrder.deadline = protocolParent.deadline;
		input.parentOrder.orderState = protocolParent.state;
	}
	input.freezeSpatialPlanForActiveParent = ownsCurrentParent;

	const RCBotEmpiresSquadRuntime::Result decision =
		g_empireSquadRuntimeShadow.Observe(input,
			RecordEmpiresSquadRuntimeTelemetry, this);
	if (!ownsCurrentParent || !g_empireSquadMoveRecipient.HasActiveParent())
		return;

	const double now = input.now;
	const RCBotOrder::OrderKey parentKey = {
		protocolParent.orderId, protocolParent.generation };
	(void)g_empireSquadMoveRecipient.Update(now);
	if (!g_empireSquadMoveRecipient.HasActiveParent())
		return;

	RCBotSquadOrder::SquadMembershipObservation currentMembership =
		g_empireSquadMoveIdentityTracker.Observe(scopedSquadId,
			[&input]() {
				std::vector<RCBotOrder::RecipientId> ids;
				ids.reserve(input.members.size());
				for (const auto& member : input.members)
					ids.push_back(member.state.memberId);
				return ids;
			}());
	if (currentMembership.recipient != protocolParent.recipient)
	{
		(void)g_empireSquadMoveRecipient.CancelActiveParent(
			RCBotOrder::DetailReason::STALE_CONTEXT, now);
		return;
	}
	RCBotSquadOrder::SquadMembershipSnapshot currentSnapshot;
	currentSnapshot.recipient = currentMembership.recipient;
	currentSnapshot.members = currentMembership.members;
	(void)g_empireSquadMoveRecipient.ObserveMembership(parentKey,
		currentSnapshot, now);
	for (const auto& member : input.members)
	{
		bool memberBlockedByOwner = false;
		if (member.state.eligible)
		{
			edict_t* memberEdict = CBotGlobals::playerByUserId(
				static_cast<int>(member.state.memberId));
			CBot* memberBot = memberEdict != nullptr ?
				CBots::getBotPointer(memberEdict) : nullptr;
			if (memberBot != nullptr &&
				EmpiresActionArbitration::BlocksSquadSpatialMove(
					static_cast<CBotEmpires*>(memberBot)->captureEmpiresActionOwnerSnapshot()))
			{
				memberBlockedByOwner = true;
			}
		}
		if (member.state.eligible && !memberBlockedByOwner)
			continue;
		(void)g_empireSquadMoveRecipient.ObserveMemberLifecycle(parentKey,
			protocolParent.recipient, member.state.memberId,
			memberBlockedByOwner ? RCBotOrder::DetailReason::CANCELLED :
				RCBotOrder::DetailReason::DEATH_OR_LIFECYCLE, now);
	}
	if (!g_empireSquadMoveRecipient.HasActiveParent())
		return;

	if (!decision.Accepted() || !decision.current || !decision.autonomous ||
		decision.parentOrder.orderId != parentKey.orderId ||
		decision.parentOrder.generation != parentKey.generation ||
		decision.identity.squadGeneration != protocolParent.recipient.generation)
	{
		(void)g_empireSquadMoveRecipient.CancelActiveParent(
			RCBotOrder::DetailReason::STALE_CONTEXT, now);
		return;
	}
	if (g_empireSquadMoveRecipient.ChildrenDispatched() &&
		!decision.semanticChange)
		return;

	RCBotSquadMovement::Input movementInput;
	movementInput.identity = decision.identity;
	movementInput.decisionRevision = decision.decisionRevision;
	movementInput.formationGeneration = decision.formationGeneration;
	movementInput.parentOrder = decision.parentOrder;
	movementInput.participation = decision.decision.participation;
	movementInput.formation = decision.formation;
	movementInput.now = now;
	for (const auto& member : decision.decision.canonicalMembers)
		movementInput.memberSnapshot.push_back(member.memberId);
	const RCBotSquadMovement::Result movement =
		RCBotSquadMovement::Resolve(movementInput);
	if (!movement.valid)
	{
		if (logger != nullptr)
			logger->Log(LogLevel::ERROR,
				"Empires squad spatial movement rejected parent=%llu/%llu squad_generation=%llu decision_revision=%llu formation_generation=%llu diagnostic=%d",
				static_cast<unsigned long long>(parentKey.orderId),
				static_cast<unsigned long long>(parentKey.generation),
				static_cast<unsigned long long>(decision.identity.squadGeneration),
				static_cast<unsigned long long>(decision.decisionRevision),
				static_cast<unsigned long long>(decision.formationGeneration),
				static_cast<int>(movement.diagnostic));
		if (!g_empireSquadMoveRecipient.ChildrenDispatched())
		{
			std::vector<RCBotSquadOrder::ChildMovementTarget> excluded;
			for (const auto memberId :
				g_empireSquadMoveRecipient.ActiveMemberSnapshot())
			{
				RCBotSquadOrder::ChildMovementTarget target;
				target.memberId = memberId;
				excluded.push_back(target);
			}
			(void)g_empireSquadMoveRecipient.DispatchChildren(parentKey,
				excluded, now);
		}
		else
			(void)g_empireSquadMoveRecipient.CancelActiveParent(
				RCBotOrder::DetailReason::STALE_CONTEXT, now);
		return;
	}

	if (!g_empireSquadMoveRecipient.ChildrenDispatched())
	{
		const std::vector<RCBotOrder::RecipientId> snapshotMembers =
			g_empireSquadMoveRecipient.ActiveMemberSnapshot();
		if (snapshotMembers.empty())
		{
			(void)g_empireSquadMoveRecipient.CancelActiveParent(
				RCBotOrder::DetailReason::STALE_CONTEXT, now);
			return;
		}
		std::vector<RCBotSquadOrder::ChildMovementTarget> targets;
		targets.reserve(snapshotMembers.size());
		for (const auto memberId : snapshotMembers)
		{
			RCBotSquadOrder::ChildMovementTarget target;
			target.memberId = memberId;
			const auto resolved = std::find_if(movement.members.begin(),
				movement.members.end(), [memberId](const auto& value) {
					return value.memberId == memberId;
				});
			if (resolved != movement.members.end() && resolved->hasTarget)
			{
				target.hasTarget = true;
				target.target = resolved->target;
				target.slotId = resolved->slotId;
				target.squadGeneration = decision.identity.squadGeneration;
				target.decisionRevision = decision.decisionRevision;
				target.formationGeneration = decision.formationGeneration;
				target.claimResourceKind = static_cast<std::uint8_t>(
					resolved->claimKey.resourceKind);
				target.claimResourceId = resolved->claimKey.resourceId;
				target.claimResourceGeneration =
					resolved->claimKey.resourceGeneration;
			}
			targets.push_back(target);
		}
		(void)g_empireSquadMoveRecipient.SetNavigationSinks(
			StartEmpiresSquadSpatialNavigation,
			CancelEmpiresSquadSpatialNavigation);
		(void)g_empireSquadMoveRecipient.DispatchChildren(parentKey,
			targets, now);
		return;
	}

	for (const auto& resolved : movement.members)
	{
		const std::vector<RCBotSquadOrder::ChildExecution> children =
			g_empireSquadMoveRecipient.ActiveChildren();
		const auto active = std::find_if(children.begin(), children.end(),
			[&resolved](const auto& child) {
				return child.memberId == resolved.memberId &&
					!RCBotOrder::IsTerminal(child.record.state);
			});
		if (active == children.end())
			continue;
		if (!resolved.hasTarget)
		{
			(void)g_empireSquadMoveRecipient.ObserveMemberLifecycle(parentKey,
				protocolParent.recipient, resolved.memberId,
				RCBotOrder::DetailReason::DEATH_OR_LIFECYCLE, now);
			continue;
		}
		RCBotSquadOrder::ChildMovementTarget target;
		target.memberId = resolved.memberId;
		target.hasTarget = true;
		target.target = resolved.target;
		target.slotId = resolved.slotId;
		target.squadGeneration = decision.identity.squadGeneration;
		target.decisionRevision = decision.decisionRevision;
		target.formationGeneration = decision.formationGeneration;
		target.claimResourceKind = static_cast<std::uint8_t>(
			resolved.claimKey.resourceKind);
		target.claimResourceId = resolved.claimKey.resourceId;
		target.claimResourceGeneration = resolved.claimKey.resourceGeneration;
		(void)g_empireSquadMoveRecipient.ReplaceChildMovementTarget(parentKey,
			active->key, resolved.memberId, target, now);
	}
}

void CBotEmpires::observeEmpiresSquadGameplay()
{
	// Empires exposes the squad membership tuple through public SendProps and
	// accepts the normal client command `emp_squad_join <id>`. Keep this first
	// gameplay step deliberately small: only normal fake clients may cooperate,
	// a human-owned squad is never selected, and all decisions are based on the
	// public squad id/position readback. Formation movement and leader powers are
	// separate, not implied by this membership bridge.
	if (m_pEdict == nullptr ||
		m_pPlayerInfo == nullptr || helpers == nullptr || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsObserver() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0 || !rcbot_bots_form_squads.GetBool())
	{
		return;
	}

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;

	int squad = -1;
	int position = -1;
	bool explicitLeader = false;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad))
		return;
	(void)readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position);
	const bool explicitLeaderKnown = readEmpiresEntityBoolProperty(m_pEdict,
		"m_bSquadLeader", explicitLeader);
	const bool explicitLeaderChanged = explicitLeaderKnown !=
		m_squad.leaderKnownObserved ||
		(explicitLeaderKnown && explicitLeader != m_squad.leaderObserved);

	if (squad != m_squad.observed ||
		position != m_squad.positionObserved || explicitLeaderChanged)
	{
		const bool positionIsLeader = position == 0;
		const bool positionChanged =
			(m_squad.positionObserved == 0) != positionIsLeader;
		char detail[192] = {};
		snprintf(detail, sizeof(detail),
			"source=public-sendprop;position=%d;position_is_leader=%d;explicit_leader_known=%d;explicit_leader=%d;encoding_match=%d",
			position, positionIsLeader ? 1 : 0,
			explicitLeaderKnown ? 1 : 0, explicitLeader ? 1 : 0,
			explicitLeaderKnown && positionIsLeader == explicitLeader ? 1 : 0);
		if (m_squad.observed <= 0 && squad > 0)
			EmpiresAnalysis::RecordBotEvent(this, "SQUAD_JOIN", nullptr,
				"source=public-sendprop");
		else if (m_squad.observed > 0 && squad <= 0)
			EmpiresAnalysis::RecordBotEvent(this, "SQUAD_LEAVE", nullptr,
				"source=public-sendprop");
		if (m_squad.observed > 0 && squad > 0 &&
			(positionChanged || (m_squad.leaderKnownObserved &&
				explicitLeaderKnown && explicitLeaderChanged)))
			EmpiresAnalysis::RecordBotEvent(this, "SQUAD_LEADER_CHANGED", nullptr,
				detail);
		if (squad > 0)
			EmpiresAnalysis::RecordBotEvent(this,
				"SQUAD_LEADER_ENCODING_OBSERVED", nullptr, detail);
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad=state userid=%d team=%d squad=%d position=%d position_is_leader=%d explicit_leader_known=%d explicit_leader=%d encoding_match=%d source=public-sendprop",
			engine->GetPlayerUserId(m_pEdict), team, squad, position,
			positionIsLeader ? 1 : 0, explicitLeaderKnown ? 1 : 0,
			explicitLeader ? 1 : 0,
			explicitLeaderKnown && positionIsLeader == explicitLeader ? 1 : 0);
		m_squad.observed = squad;
		m_squad.positionObserved = position;
		m_squad.leaderObserved = explicitLeader;
		m_squad.leaderKnownObserved = explicitLeaderKnown;
	}

	bool humanOnServer = false;
	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer != nullptr && !pPlayer->IsFree() && pInfo != nullptr &&
			pInfo->IsConnected() && !pInfo->IsFakeClient() && !pInfo->IsHLTV())
		{
			humanOnServer = true;
			break;
		}
	}

	if (squad > 0)
	{
		// Playtest 10.12.: The bot commander stays outside pure-bot squads so it never occupies
		// a squad slot or gets promoted to Squad 1 Leader while seated in the CV.
		if ((m_commanderEntry.stage != 0 || m_commanderBuild.stage != 0 || commanderVehicleEntryActive()) &&
			engine->Time() >= m_squad.nextActionTime)
		{
			bool sameSquadHuman = false;
			for (int index = 1; index <= gpGlobals->maxClients; ++index)
			{
				edict_t* pPlayer = engine->PEntityOfEntIndex(index);
				IPlayerInfo* pInfo = pPlayer != nullptr ?
					playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
				if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr || pInfo->IsFakeClient())
					continue;
				int mateSq = 0;
				if (readEmpiresEntityIntProperty(pPlayer, "m_iSquad", mateSq) &&
					RCBotEmpiresVacancyRevive::IsReadableSquadMember(
						pInfo->IsConnected(), pInfo->IsHLTV(),
						pInfo->GetTeamIndex(), team, mateSq, squad, pInfo->IsObserver()))
				{
					sameSquadHuman = true;
					break;
				}
			}
			if (!sameSquadHuman)
			{
				helpers->ClientCommand(m_pEdict, "emp_squad_leave\n");
				m_squad.nextActionTime = engine->Time() + 2.0f;
				m_squad.joinAttempts = 0;
				RCBOT_DIAG("[RCBOT2] squad-commander-leave userid=%d team=%d squad=%d\n",
					engine->GetPlayerUserId(m_pEdict), team, squad);
				return;
			}
		}
		// Playtest 06.12.: when a human is on the server, keep bot squads at <= 4 players so a
		// human always has a free slot. If a pure-bot squad already had 5 bots before the human
		// joined, the 5th bot leaves and joins an open squad on the next tick.
		if (humanOnServer && position >= RCBotEmpiresSquadJoin::kHumanPresentSquadCapacity &&
			engine->Time() >= m_squad.nextActionTime)
		{
			int sameSquadMembers = 0;
			bool sameSquadHuman = false;
			for (int index = 1; index <= gpGlobals->maxClients; ++index)
			{
				edict_t* pPlayer = engine->PEntityOfEntIndex(index);
				IPlayerInfo* pInfo = pPlayer != nullptr ?
					playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
				if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr)
					continue;
				int mateSq = 0;
				if (readEmpiresEntityIntProperty(pPlayer, "m_iSquad", mateSq) &&
					RCBotEmpiresVacancyRevive::IsReadableSquadMember(
						pInfo->IsConnected(), pInfo->IsHLTV(),
						pInfo->GetTeamIndex(), team, mateSq, squad, pInfo->IsObserver()))
				{
					++sameSquadMembers;
					if (!pInfo->IsFakeClient())
						sameSquadHuman = true;
				}
			}
			if (!sameSquadHuman && sameSquadMembers > RCBotEmpiresSquadJoin::kHumanPresentSquadCapacity)
			{
				helpers->ClientCommand(m_pEdict, "emp_squad_leave\n");
				m_squad.nextActionTime = engine->Time() + 2.0f;
				m_squad.joinAttempts = 0;
				RCBOT_DIAG("[RCBOT2] squad-cap-leave userid=%d team=%d squad=%d pos=%d members=%d\n",
					engine->GetPlayerUserId(m_pEdict), team, squad, position, sameSquadMembers);
				return;
			}
		}
		tickEmpiresSquadLeadershipPolicy();
		return;
	}
	if (m_commanderEntry.stage != 0 || m_commanderBuild.stage != 0 || commanderVehicleEntryActive())
		return;
	if (engine->Time() < m_squad.nextActionTime ||
		m_squad.joinAttempts >= 3)
	{
		return;
	}

	int unassignedBotCount = 0;
	int teamBotCount = 0; // TODO 32 lane squads: bots on this team, the bot itself included
	int lowestUnassignedBotUserId = 0;
	std::vector<RCBotEmpiresSquadJoin::SquadObservation> squads;
	const int currentUserId = engine->GetPlayerUserId(m_pEdict);

	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr ||
			!pInfo->IsConnected() || pInfo->IsHLTV() ||
			pInfo->GetTeamIndex() != team)
		{
			continue;
		}

		int teammateSquad = 0;
		const bool teammateSquadKnown = readEmpiresEntityIntProperty(
			pPlayer, "m_iSquad", teammateSquad);
		if (!teammateSquadKnown)
			continue;

		if (teammateSquad > 0)
		{
			auto found = std::find_if(squads.begin(), squads.end(),
				[teammateSquad](const RCBotEmpiresSquadJoin::SquadObservation& item)
				{ return item.id == teammateSquad; });
			if (found == squads.end())
			{
				squads.push_back({ teammateSquad, 1, !pInfo->IsFakeClient() });
			}
			else
			{
				++found->members;
				if (!pInfo->IsFakeClient())
					found->humanOwned = true;
			}
		}

		if (!pInfo->IsFakeClient())
			continue;

		CBot* pOtherBot = CBots::getBotPointer(pPlayer);
		if (pOtherBot == nullptr)
			continue;
		++teamBotCount;
		if (teammateSquad > 0)
			continue;

		if (pInfo->IsDead() || pInfo->GetHealth() <= 0)
			continue;

		++unassignedBotCount;
		const int userId = engine->GetPlayerUserId(pPlayer);
		if (userId > 0 && (lowestUnassignedBotUserId == 0 ||
			userId < lowestUnassignedBotUserId))
		{
			lowestUnassignedBotUserId = userId;
		}
	}

	RCBotEmpiresSquadJoin::Input input;
	input.humanPresent = humanOnServer;
	// TODO 32: one bot squad per lane (the commander bot does not join a squad).
	if (rcbot_empires_squad_lane_split.GetBool())
		input.targetSize = RCBotEmpiresSquadJoin::LaneSquadSize((std::max)(0, teamBotCount - 1), humanOnServer);
	input.ownSquad = squad;
	input.attempts = m_squad.joinAttempts;
	input.unassignedBots = unassignedBotCount;
	input.lowestUnassignedUserId = lowestUnassignedBotUserId;
	input.currentUserId = currentUserId;
	input.squads = std::move(squads);
	const RCBotEmpiresSquadJoin::Result candidate =
		RCBotEmpiresSquadJoin::Select(input);
	if (candidate.status != RCBotEmpiresSquadJoin::Status::JOIN)
		return;
	const int selectedSquad = candidate.squadId;
	if (selectedSquad <= 0)
	{
		m_squad.nextActionTime = engine->Time() + 10.0f;
		return;
	}

	char command[64] = {};
	snprintf(command, sizeof(command), "emp_squad_join %d\n", selectedSquad);
	helpers->ClientCommand(m_pEdict, command);
	++m_squad.joinAttempts;
	m_squad.nextActionTime = engine->Time() + 5.0f;
	logger->Log(LogLevel::INFO,
		"Empires gameplay squad=join-requested userid=%d team=%d squad_id=%d attempts=%d command=%s reason=%s",
		currentUserId, team, selectedSquad, m_squad.joinAttempts, command,
		candidate.squadId <= 1 ? "first-available-squad" : "first-free-or-next-sequential");
}

void CBotEmpires::clearEmpiresStartAnchorRecovery()
{
	m_capture.startAnchorRecovery.reset();
	m_capture.startAnchorRecoveryWaypoint = -1;
	m_capture.startAnchorRecoveryStartOrigin = vec3_origin;
	m_capture.startAnchorRecoveryStartTime = 0.0f;
}

void CBotEmpires::resetEmpiresSquadGoalState()
{
	m_squad.goalTaskIssued = false;
	m_squad.goalReached = false;
	m_squad.goalGeneration = -1;
	m_squad.goalWaypoint = -1;
	m_squad.goalLeaderUserId = -1;
	m_squad.goalRecoveryAttempts = 0;
	m_squad.goalOrigin = vec3_origin;
	m_squad.goalTarget = vec3_origin;
}

int CBotEmpires::recoveryEpisodeBotId() const
{
	if (engine == nullptr || m_pEdict == nullptr)
		return -1;
	const int userId = engine->GetPlayerUserId(m_pEdict);
	return userId > 0 ? userId : engine->IndexOfEdict(m_pEdict);
}

void CBotEmpires::ensureEmpiresRecoveryEpisode(
	const RCBotRecovery::Domain domain, const char* subjectId,
	const std::uint64_t domainGeneration, const char* reason)
{
	if (subjectId == nullptr || *subjectId == '\0' ||
		domain == RCBotRecovery::Domain::UNKNOWN)
		return;

	if (!getRecoveryEpisodeIdentity().IsActive() &&
		m_recovery.tracker.HasActive())
	{
		// A base lifecycle reset already emitted the terminal observation. Drop
		// only the stale local tracker value before opening the new life/domain.
		m_recovery.tracker.End();
	}

	const RCBotRecovery::RecoveryEpisodeIdentity& previous =
		m_recovery.tracker.Active();
	const int botId = recoveryEpisodeBotId();
	const std::uint64_t lifeGeneration = getRecoveryLifeGeneration();
	const bool sameGoal = previous.IsActive() &&
		previous.botId == botId &&
		previous.lifeGeneration == lifeGeneration &&
		previous.domain == domain &&
		previous.subjectId == subjectId &&
		previous.domainGeneration == domainGeneration;
	if (!sameGoal && previous.IsActive())
	{
		EmpiresAnalysis::RecordRecoveryEpisodeReplacement(this, previous,
			reason != nullptr ? reason : "practical-goal-replaced");
		EmpiresAnalysis::RecordRecoveryEpisodeEnd(this, previous,
			"GOAL_REPLACED");
		m_recovery.tracker.End();
		clearRecoveryEpisodeIdentity();
	}

	bool reused = false;
	const RCBotRecovery::RecoveryEpisodeIdentity identity =
		m_recovery.tracker.Start(botId, lifeGeneration, domain,
			subjectId, domainGeneration, &reused);
	setRecoveryEpisodeIdentity(identity);
	m_recovery.policy.ObserveEpisode(identity);
	if (!sameGoal && domain == RCBotRecovery::Domain::CAPTURE)
		m_recovery.captureProgress = -1;
	if (reused)
		EmpiresAnalysis::RecordRecoveryEpisodeReuse(this, identity,
			reason != nullptr ? reason : "same-practical-goal");
	else
		EmpiresAnalysis::RecordRecoveryEpisodeBegin(this, identity,
			reason != nullptr ? reason : "practical-goal-selected");
}

void CBotEmpires::reuseEmpiresRecoveryEpisode(const char* reason)
{
	if (getRecoveryEpisodeIdentity().IsActive())
		EmpiresAnalysis::RecordRecoveryEpisodeReuse(this,
			getRecoveryEpisodeIdentity(),
			reason != nullptr ? reason : "same-practical-goal");
}

void CBotEmpires::endEmpiresRecoveryEpisode(const char* reason)
{
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (identity.IsActive())
	{
		if (reason != nullptr && std::strcmp(reason, "SUCCESS") == 0)
			EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
				"RECOVERY_SUCCESS", identity,
				m_recovery.policy.ConsecutiveExhaustions(),
				"domain-success");
		EmpiresAnalysis::RecordRecoveryEpisodeEnd(this, identity,
			reason != nullptr ? reason : "UNKNOWN");
	}
	m_recovery.tracker.End();
	m_recovery.policy.Reset();
	clearRecoveryEpisodeIdentity();
	m_recovery.capturePoint = -1;
	m_recovery.captureProgress = -1;
	m_recovery.squadTeam = -1;
	m_recovery.squad = -1;
	m_recovery.squadGeneration = -1;
	m_recovery.squadWaypoint = -1;
}

void CBotEmpires::observeEmpiresRecoveryDomainExhausted(const char* reason)
{
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive())
		return;

	const RCBotRecovery::DomainExhaustionResult result =
		m_recovery.policy.RecordDomainExhausted(identity,
			engine != nullptr ? static_cast<double>(engine->Time()) : 0.0);
	EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
		"RECOVERY_DOMAIN_EXHAUSTED", identity,
		result.consecutiveExhaustions,
		reason != nullptr ? reason : "domain-recovery-exhausted");
	if (!result.suppressionStarted)
		return;

	if (identity.domain == RCBotRecovery::Domain::SQUAD)
	{
		// Squad remains shadow-only in v1.  This event is the complete
		// diagnostic decision; no shared order, goal or route is changed.
		EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
			"SQUAD_RECOVERY_WOULD_SUPPRESS", identity,
			result.consecutiveExhaustions, "shadow-only");
	}
	else if (identity.domain == RCBotRecovery::Domain::CAPTURE)
	{
		EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
			"RECOVERY_SUPPRESSION_STARTED", identity,
			result.consecutiveExhaustions,
			eta_recovery_active.GetBool() ? "capture-active" :
				"capture-active-disabled");
	}
}

void CBotEmpires::observeEmpiresRecoveryProgress(const char* reason)
{
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive() ||
		!m_recovery.policy.RecordMeaningfulProgress(identity))
		return;

	EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
		"RECOVERY_PROGRESS_RESET", identity, 0,
		reason != nullptr ? reason : "meaningful-domain-progress");
}

bool CBotEmpires::isEmpiresCaptureCandidateSuppressed(const int pointIndex)
{
	if (!eta_recovery_active.GetBool() || engine == nullptr || pointIndex < 0)
		return false;
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive() || identity.domain != RCBotRecovery::Domain::CAPTURE ||
		identity.subjectId != std::to_string(pointIndex))
		return false;

	const RCBotRecovery::SuppressionCheck check =
		m_recovery.policy.CheckSuppression(identity,
			static_cast<double>(engine->Time()));
	if (check == RCBotRecovery::SuppressionCheck::EXPIRED)
	{
		EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
			"RECOVERY_SUPPRESSION_EXPIRED", identity,
			m_recovery.policy.ConsecutiveExhaustions(),
			"suppression-window-expired");
		return false;
	}
	if (check != RCBotRecovery::SuppressionCheck::SUPPRESSED)
		return false;

	if (m_recovery.policy.MarkSuppressionApplied(identity))
	{
		EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
			"RECOVERY_SUPPRESSION_APPLIED", identity,
			m_recovery.policy.ConsecutiveExhaustions(),
			"capture-candidate-skipped");
	}
	return true;
}

bool CBotEmpires::hasActiveEmpiresSquadRecoveryGoal() const
{
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive() ||
		identity.domain != RCBotRecovery::Domain::SQUAD)
		return false;

	const EmpiresSquadGoalState* pGoal = empSquadGoalState(
		m_recovery.squadTeam, m_recovery.squad);
	return pGoal != nullptr && pGoal->active &&
		pGoal->generation == m_recovery.squadGeneration &&
		pGoal->waypoint == m_recovery.squadWaypoint;
}

void CBotEmpires::observeEmpiresRecoveryEpisode()
{
	const int team = getTeam();
	if (m_recovery.lastTeam >= 0 && team != m_recovery.lastTeam &&
		getRecoveryEpisodeIdentity().IsActive())
	{
		endEmpiresRecoveryEpisode("TEAM_CHANGE");
	}
	m_recovery.lastTeam = team;

	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive() || identity.domain != RCBotRecovery::Domain::CAPTURE ||
		m_recovery.capturePoint < 0)
		return;

	CBotMod* currentMod = CBotGlobals::getCurrentMod();
	if (currentMod == nullptr || currentMod->getBotType() != BOTTYPE_EMPIRES)
		return;
	const CEmpiresMod* empiresMod = static_cast<const CEmpiresMod*>(currentMod);
	for (const CEmpiresMod::CapturePointObservation& point :
		empiresMod->getCapturePoints())
	{
		if (!point.pointIndexKnown ||
			point.pointIndex != m_recovery.capturePoint)
			continue;
		if (point.progressKnown)
		{
			if (m_recovery.captureProgress >= 0 &&
				point.progress > m_recovery.captureProgress)
			{
				observeEmpiresRecoveryProgress("capture-objective-progress");
			}
			m_recovery.captureProgress = point.progress;
		}
		if (point.teamOwnerKnown && point.teamOwner == team)
		{
			const std::string detail = "point=" +
				std::to_string(m_recovery.capturePoint) + ";" +
				getEmpiresCombatCorrelation();
			EmpiresAnalysis::RecordBotEvent(this, "CAPTURE_COMPLETED",
				nullptr, detail.c_str());
			endEmpiresRecoveryEpisode("SUCCESS");
		}
		else if ((team == EMP_TEAM_NF ? point.nfCappableKnown :
			point.beCappableKnown) &&
			((team == EMP_TEAM_NF && point.nfCappable == 0) ||
				(team == EMP_TEAM_BE && point.beCappable == 0)))
		{
			const std::string detail = "point=" +
				std::to_string(m_recovery.capturePoint) + ";" +
				getEmpiresCombatCorrelation();
			EmpiresAnalysis::RecordBotEvent(this, "OBJECTIVE_INVALIDATED",
				nullptr, detail.c_str());
			endEmpiresRecoveryEpisode("DOMAIN_INVALID");
		}
		break;
	}
}

int CBotEmpires::countEmpiresSquadBots(const int team, const int squad) const
{
	if ((team != EMP_TEAM_NF && team != EMP_TEAM_BE) || squad <= 0 ||
		squad >= 64 || engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr)
	{
		return 0;
	}

	int count = 0;
	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr)
		{
			continue;
		}

		int observedSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad", observedSquad) ||
			!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
				pInfo->IsConnected(), pInfo->IsHLTV(),
				pInfo->GetTeamIndex(), team, observedSquad, squad, pInfo->IsObserver()))
		{
			continue;
		}

		// A human-owned squad is outside the autonomous coordination boundary.
		// Do not turn an observed human squad into a bot formation target.
		if (!pInfo->IsFakeClient())
			return -1;

		CBot* pOtherBot = CBots::getBotPointer(pPlayer);
		if (pOtherBot == nullptr ||
			pInfo->IsDead() || pInfo->GetHealth() <= 0)
		{
			continue;
		}
		++count;
	}

	return count;
}

int CBotEmpires::findEmpiresSquadLeader(const int team, const int squad) const
{
	if ((team != EMP_TEAM_NF && team != EMP_TEAM_BE) || squad <= 0 ||
		squad >= 64 || engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr)
	{
		return -1;
	}

	// Wave 2 unified squad rule: Human > Bot-Engineer > Rest.
	// A human-led squad no longer returns -1 blindly; if a connected human is in the squad,
	// return that human's userId when alive (so squad bots can follow loosely offset), and -1
	// only while the human is dead (bots resume following once the human respawns).
	std::vector<RCBotEmpiresLeadActuation::SquadLeaderCandidate> candidates;
	bool humanInSquad = false;
	bool humanAliveInSquad = false;
	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr)
		{
			continue;
		}

		int observedSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad", observedSquad) ||
			!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
				pInfo->IsConnected(), pInfo->IsHLTV(),
				pInfo->GetTeamIndex(), team, observedSquad, squad, pInfo->IsObserver()))
		{
			continue;
		}

		const bool isHuman = EmpiresIsHuman(pPlayer);
		const bool alive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
			pInfo->IsConnected(), pInfo->IsObserver(), pInfo->IsDead(),
			pInfo->GetHealth(), EmpiresPlayerLifeStateDead(pPlayer));
		if (isHuman)
		{
			humanInSquad = true;
			if (!alive)
				continue;
			humanAliveInSquad = true;
		}
		else
		{
			CBot* pOtherBot = CBots::getBotPointer(pPlayer);
			if (pOtherBot == nullptr || !alive)
				continue;
		}

		int observedPosition = -1;
		const bool posKnown = readEmpiresEntityIntProperty(pPlayer, "m_iSquadPosition", observedPosition);
		int classId = -1;
		bool classDesired = false, classDesiredKnown = false;
		const char* classProp = nullptr;
		if (!isHuman)
			(void)readEmpiresClass(pPlayer, classId, classDesired, classDesiredKnown, classProp);

		const int userId = engine->GetPlayerUserId(pPlayer);
		RCBotEmpiresLeadActuation::SquadLeaderCandidate cand;
		cand.userId = userId > 0 ? userId : index;
		cand.entIndex = index;
		cand.position = posKnown ? observedPosition : -1;
		cand.positionKnown = posKnown;
		cand.connected = true;
		cand.alive = alive;
		cand.human = isHuman;
		cand.classId = classId;
		candidates.push_back(cand);
	}

	if (humanInSquad && !humanAliveInSquad)
		return -1;
	return RCBotEmpiresLeadActuation::SelectPreferredSquadLeader(candidates);
}

bool EmpiresChatReviveBlocksHumanLeadHandoff(int team, int squad, float now);

void CBotEmpires::tickEmpiresSquadLeadershipPolicy()
{
	using namespace RCBotEmpiresLeadActuation;

	if (m_pEdict == nullptr || m_pPlayerInfo == nullptr ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsHLTV())
		return;

	if (g_empiresLeadActuationActive)
	{
		const float elapsed = gpGlobals->curtime - g_empiresLeadActuationSubmitTime;
		if (elapsed > 6.0f || elapsed < -0.1f)
		{
			g_empiresLeadActuationActive = false;
			g_empiresLeadActuationLastResult = LeadActuationStatus::FAILED;
		}
	}

	// If we initiated a lead handoff (and vacancy-revive doesn't own the actuation slot), poll it.
	if (m_squad.leadPolicyPending)
	{
		if (g_vacancyTransaction.active)
		{
			m_squad.leadPolicyPending = false;
		}
		else
		{
			const LeadActuationStatus st = pollEmpiresSquadLeadActuation();
			if (st != LeadActuationStatus::REQUESTED)
				m_squad.leadPolicyPending = false;
		}
	}

	const float now = gpGlobals->curtime;
	if (now < m_squad.leadPolicyNext)
		return;
	m_squad.leadPolicyNext = now + 2.0f;

	if (g_vacancyTransaction.active || g_empiresLeadActuationActive)
		return;

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;

	int squad = -1;
	int position = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0 ||
		!readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position) || position != 0)
		return;

	// Do not hand lead back to a dead human while an Engineer-Bot was temporarily promoted
	// to fire their requested squad-chat Revive.
	if (EmpiresChatReviveBlocksHumanLeadHandoff(team, squad, now))
		return;

	std::vector<SquadLeaderCandidate> members;
	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr && !pPlayer->IsFree() ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pInfo == nullptr)
			continue;
		int mSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad", mSquad) ||
			!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
				pInfo->IsConnected(), pInfo->IsHLTV(),
				pInfo->GetTeamIndex(), team, mSquad, squad, pInfo->IsObserver()))
			continue;
		const bool isHuman = EmpiresIsHuman(pPlayer);
		if (!isHuman)
		{
			CBot* otherBot = CBots::getBotPointer(pPlayer);
			if (otherBot == nullptr)
				continue;
			const CBotEmpires* otherEmp = static_cast<const CBotEmpires*>(otherBot);
			// Playtest 10.12.: Never promote a seated/entering bot commander to Squad Lead.
			if (otherEmp->m_commanderEntry.stage != 0 || otherEmp->m_commanderBuild.stage != 0 ||
				otherEmp->commanderVehicleEntryActive())
				continue;
		}
		int mPos = -1;
		const bool posKnown = readEmpiresEntityIntProperty(pPlayer, "m_iSquadPosition", mPos);
		int classId = -1;
		bool classDesired = false, classDesiredKnown = false;
		const char* classProp = nullptr;
		if (!isHuman)
			(void)readEmpiresClass(pPlayer, classId, classDesired, classDesiredKnown, classProp);

		SquadLeaderCandidate c;
		c.userId = engine->GetPlayerUserId(pPlayer);
		c.entIndex = index;
		c.position = posKnown ? mPos : -1;
		c.positionKnown = posKnown;
		c.connected = true;
		c.alive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
			pInfo->IsConnected(), pInfo->IsObserver(), pInfo->IsDead(),
			pInfo->GetHealth(), EmpiresPlayerLifeStateDead(pPlayer));
		c.human = isHuman;
		c.classId = classId;
		members.push_back(c);
	}

	int issuerUid = -1;
	int targetUid = -1;
	const char* reason = "none";
	if (!ShouldHandOffSquadLead(members, issuerUid, targetUid, &reason))
		return;
	if (!rcbot_bots_form_squads.GetBool() && !EmpiresIsHumanUserId(targetUid))
		return;
	if (issuerUid != engine->GetPlayerUserId(m_pEdict))
		return;

	if (requestEmpiresSquadLeadActuation(issuerUid, targetUid))
	{
		m_squad.leadPolicyPending = true;
		RCBOT_DIAG("[RCBOT2] squad-lead-handoff reason=%s team=%d squad=%d from=%d to=%d\n",
			reason, team, squad, issuerUid, targetUid);
	}
}

bool CBotEmpires::isFollowingHumanSquadLeader() const
{
	if (!rcbot_empires_follow_human_squadleader.GetBool() || !rcbot_bots_form_squads.GetBool() ||
		m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsFakeClient() ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr)
		return false;

	if (hasActiveHumanCommanderOrder() || hasActiveEmpiresMoveAnchor())
		return false;

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;

	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	if (leaderUserId <= 0 || !EmpiresIsHumanUserId(leaderUserId))
		return false;

	edict_t* leader = CBotGlobals::playerByUserId(leaderUserId);
	IPlayerInfo* leaderInfo = leader != nullptr && !leader->IsFree() ?
		playerinfomanager->GetPlayerInfo(leader) : nullptr;
	if (leaderInfo == nullptr || !leaderInfo->IsConnected() || leaderInfo->IsObserver() ||
		leaderInfo->GetTeamIndex() != team)
		return false;

	const bool leaderAlive = !leaderInfo->IsDead() && leaderInfo->GetHealth() > 0 &&
		!EmpiresPlayerLifeStateDead(leader);
	bool commanderFlag = false;
	bool leaderInCv = CEmpiresMod::readCommanderFlag(leader, commanderFlag) && commanderFlag;
	if (!leaderInCv)
	{
		const int vehIdx = EmpiresVehiclePlayerVehicle(this, leader);
		if (vehIdx > 0 && vehIdx < gpGlobals->maxEntities)
		{
			edict_t* veh = engine->PEntityOfEntIndex(vehIdx);
			const char* vcls = veh != nullptr && !veh->IsFree() ? veh->GetClassName() : nullptr;
			if (vcls != nullptr && (std::strcmp(vcls, "emp_nf_commander") == 0 ||
				std::strcmp(vcls, "emp_imp_commander") == 0))
				leaderInCv = true;
		}
	}

	return RCBotEmpiresLeadActuation::ShouldFollowHumanSquadLeader(
		true, true, true, leaderAlive, leaderInCv, false);
}

bool CBotEmpires::handleEmpiresFollowHumanSquadLeader(const bool regroupOnly)
{
	if (!isFollowingHumanSquadLeader() || !isAlive() || m_pSchedules == nullptr ||
		empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 ||
		commanderDutyBlocksSideTasks() || m_buildAssign.stage > 0 ||
		EmpiresIsEngibot(m_pEdict))
		return false;

	const int team = m_pPlayerInfo->GetTeamIndex();
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;

	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	edict_t* leader = leaderUserId > 0 ? CBotGlobals::playerByUserId(leaderUserId) : nullptr;
	if (leader == nullptr || leader->IsFree())
		return false;

	const int leaderEnt = engine->IndexOfEdict(leader);
	const EmpiresPriority::GuardTargetKind followKind = classifyEmpiresGuardTarget(leaderEnt);
	const EmpiresPriority::GuardLeashProfile followProfile =
		EmpiresPriority::LeashProfileForGuardTarget(followKind);
	const Vector leaderOrigin = CBotGlobals::entityOrigin(leader);
	const Vector origin = getOrigin();
	const float distToLeader = (leaderOrigin - origin).Length2D();
	// Wave 4: tight follow trigger (240 HU for human on foot, 400 HU in vehicle).
	// In early regroup mode (before unrelated side detours), take over as soon as separated
	// beyond the follow trigger so bots stay closely beside the human squadleader.
	if (regroupOnly && distToLeader <= followProfile.followTriggerDist)
		return false;

	const Vector desiredSpot = computeEmpiresGuardFollowSpot(leader, followKind);
	const float now = gpGlobals->curtime;
	const float distToSpot = (desiredSpot - origin).Length2D();
	const bool tooCloseToHuman = distToLeader < followProfile.personalSpaceMinDist;
	const bool needMove = distToLeader > followProfile.followTriggerDist ||
		distToSpot > (followKind == EmpiresPriority::GuardTargetKind::HUMAN_INFANTRY ? 140.0f : 220.0f) ||
		tooCloseToHuman;
	if (needMove)
	{
		if (m_squad.humanFollowNextNav > now + 30.0f)
			m_squad.humanFollowNextNav = 0.0f;
		const bool idle = m_pSchedules->isEmpty() && !hasActiveNavigationIntent();
		if (now >= m_squad.humanFollowNextNav &&
			(idle || (desiredSpot - m_squad.humanFollowGoal).Length2D() > followProfile.repathDist))
		{
			m_squad.humanFollowNextNav = now + (followKind == EmpiresPriority::GuardTargetKind::HUMAN_INFANTRY ? 0.8f : 1.2f);
			m_squad.humanFollowGoal = desiredSpot;
			cancelNavigationAttempt("follow-human-sl");
			m_pSchedules->freeMemory();
			if (RCBotNavMesh::IsLoaded())
			{
				if (!requestNavigation(desiredSpot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
					return false;
			}
			else
			{
				m_pSchedules->addFront(new CBotGotoOriginSched(desiredSpot));
			}
		}
		return !m_pSchedules->isEmpty() || hasActiveNavigationIntent();
	}

	// Within offset formation of the human squadleader: Engineers repair/build structures right beside the human.
	if (!regroupOnly && isEmpiresEngineerClass() && now >= m_squad.humanFollowNextNav)
	{
		m_squad.humanFollowNextNav = now + 2.0f;
		edict_t* bestBld = nullptr;
		float bestDist = followProfile.combatLeashRadius + 60.0f;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cls = e->GetClassName();
			const bool isBld = std::strncmp(cls, "emp_building", 12) == 0 &&
				std::strstr(cls, "physbox") == nullptr && std::strstr(cls, "panel") == nullptr;
			const bool isMap = EmpiresIsMapBuildableClass(cls);
			const bool isWall = std::strcmp(cls, "emp_eng_walls") == 0;
			const int cTeam = CClassInterface::getTeam(e);
			if ((!isBld && !isWall && !isMap) || (cTeam != team && !(isMap && cTeam == 0)))
				continue;
			int hp = -1, mh = -1;
			if (!readEmpiresEntityIntProperty(e, "m_iHealth", hp) ||
				!readEmpiresEntityIntProperty(e, "m_iMaxHealth", mh) || mh <= 0 || hp >= mh ||
				(isMap && hp <= 0))
				continue;
			const float d = EmpiresBuildingDistance2D(e, leaderOrigin);
			if (d < bestDist)
			{
				bestDist = d;
				bestBld = e;
			}
		}
		if (bestBld != nullptr && requestEmpiresBuildAssignment(bestBld))
			return true;
	}
	return !regroupOnly;
}

// =========================================================================
// Wave 6-9: Human chat commands (!sl, revive, ammo, vehicle handover),
// comm-kick vote following, pure-bot squad cohesion, and squad powers.
// =========================================================================
namespace
{
struct QueuedHumanSlRequest
{
	int team = 0;
	int humanUserId = 0;
	float expiresAt = 0.0f;
};
struct QueuedHumanReviveRequest
{
	int team = 0;
	int humanUserId = 0;
	int squad = 0;
	float expiresAt = 0.0f;
	bool repliedNeedPts = false;
	bool viaSaySquadCmd = false;
	int lastRepliedNeed = -1;
	int lastRepliedDead = -1;
	bool restorePending = false;
	int restoreToUserId = 0;
	int promotedEngUserId = 0;
	float reviveFiredAt = 0.0f;
	float lastPromoteAt = 0.0f;
};
EmpiresHumanFeel::ChatDispatchDebouncer s_humanChatDebouncer;
EmpiresHumanFeel::CommanderKickVoteTracker s_commVote[4];
std::uint64_t s_botLastCommVoteToken[RCBOT_MAXPLAYERS] = {};
int s_commVoteSyncTick[4] = { -1, -1, -1, -1 };
int s_commVoteSyncedCommander[4] = { 0, 0, 0, 0 };
QueuedHumanSlRequest s_queuedSlRequests[8];
QueuedHumanReviveRequest s_queuedReviveRequests[8];
float s_botNextSquadPowerAt[RCBOT_MAXPLAYERS] = {};
float s_botSquadPowerCooldownUntil[RCBOT_MAXPLAYERS] = {};
float s_botFollowNextNavAt[RCBOT_MAXPLAYERS] = {};
Vector s_botFollowLastGoal[RCBOT_MAXPLAYERS] = {};

void ResetEmpiresSquadChatAndFollowStatics()
{
	s_humanChatDebouncer.reset();
	for (auto& r : s_queuedSlRequests)
		r = QueuedHumanSlRequest{};
	for (auto& r : s_queuedReviveRequests)
		r = QueuedHumanReviveRequest{};
	for (int t = 0; t < 4; ++t)
	{
		s_commVote[t].reset();
		s_commVoteSyncTick[t] = -1;
		s_commVoteSyncedCommander[t] = 0;
	}
	for (int i = 0; i < RCBOT_MAXPLAYERS; ++i)
	{
		s_botLastCommVoteToken[i] = 0;
		s_botNextSquadPowerAt[i] = 0.0f;
		s_botSquadPowerCooldownUntil[i] = 0.0f;
		s_botFollowNextNavAt[i] = 0.0f;
		s_botFollowLastGoal[i] = Vector(0.0f, 0.0f, 0.0f);
	}
}

std::string trimLowerChat(const char* raw)
{
	return EmpiresHumanFeel::NormalizeChatCommand(raw);
}
} // namespace

void EmpiresSquadTimersLevelReset()
{
	ResetEmpiresSquadChatAndFollowStatics();
}

bool EmpiresChatReviveBlocksHumanLeadHandoff(const int team, const int squad, const float now)
{
	for (int ri = 0; ri < 8; ++ri)
	{
		if (s_queuedReviveRequests[ri].expiresAt > now &&
			s_queuedReviveRequests[ri].team == team &&
			s_queuedReviveRequests[ri].squad == squad &&
			(s_queuedReviveRequests[ri].promotedEngUserId > 0 || s_queuedReviveRequests[ri].restorePending))
			return true;
	}
	return false;
}

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player);
bool EmpiresDispatchServerClientCommand(edict_t* player, const char* cmdLine);

namespace
{
int FindActiveTeamCommanderUserId(const int team)
{
	if ((team != EMP_TEAM_NF && team != EMP_TEAM_BE) || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr)
		return 0;
	const char* wantCv = team == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
	int cvEntIdx = -1;
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		for (const EmpiresSnapshotVehicle& sv : GetEmpiresWorldSnapshot().vehicles)
		{
			if (std::strcmp(sv.className, wantCv) == 0 && sv.edict != nullptr && !sv.edict->IsFree())
			{
				cvEntIdx = engine->IndexOfEdict(sv.edict);
				break;
			}
		}
	}
	else for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
			std::strcmp(e->GetClassName(), wantCv) == 0)
		{
			cvEntIdx = i;
			break;
		}
	}
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* p = engine->PEntityOfEntIndex(i);
		if (p == nullptr || p->IsFree())
			continue;
		IPlayerInfo* pi = playerinfomanager->GetPlayerInfo(p);
		if (pi == nullptr || !pi->IsConnected() || pi->IsHLTV() || pi->GetTeamIndex() != team)
			continue;
		bool isCmd = false;
		if (CEmpiresMod::readCommanderFlag(p, isCmd) && isCmd)
			return engine->GetPlayerUserId(p);
		if (cvEntIdx > 0 && EmpiresVehiclePlayerVehicle(nullptr, p) == cvEntIdx)
			return engine->GetPlayerUserId(p);
	}
	return 0;
}

int SyncCommKickVoteCommander(const int team, const float now, const bool forceLive)
{
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return 0;
	const int tick = gpGlobals != nullptr ? gpGlobals->tickcount : -1;
	if (!forceLive && tick >= 0 && s_commVoteSyncTick[team] == tick)
		return s_commVoteSyncedCommander[team];
	const int activeCommanderUid = FindActiveTeamCommanderUserId(team);
	const int prevCommanderUid = s_commVote[team].commanderUserId;
	if (s_commVote[team].syncCommander(activeCommanderUid, now))
	{
		RCBOT_DIAG("[RCBOT2] comm-vote-epoch-reset team=%d prev_cmd=%d new_cmd=%d seat_epoch=%llu\n",
			team, prevCommanderUid, activeCommanderUid,
			static_cast<unsigned long long>(s_commVote[team].seatEpoch));
		if (activeCommanderUid > 0 && activeCommanderUid != prevCommanderUid)
			EmpiresTriggerEngineerQuotaNow(team);
	}
	s_commVoteSyncTick[team] = tick;
	s_commVoteSyncedCommander[team] = activeCommanderUid;
	return activeCommanderUid;
}
} // namespace

void EmpiresHandleHumanChatCommand(edict_t* speaker, const char* text, const bool teamOnly, const bool fromSaySquadCmd)
{
	if (speaker == nullptr || speaker->IsFree() || text == nullptr ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr)
		return;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(speaker);
	if (info == nullptr || !info->IsConnected() || !EmpiresIsHuman(speaker))
		return;
	const int team = info->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	const int userId = engine->GetPlayerUserId(speaker);
	const float now = gpGlobals->curtime;
	bool isSquadChat = false;
	bool isSquadReviveCmd = false;
	(void)RCBotEmpiresVacancyRevive::ParseSquadChatReviveTrigger(
		fromSaySquadCmd, teamOnly, text, isSquadChat, isSquadReviveCmd);
	std::string cmd = trimLowerChat(text);
	if (isSquadChat && !fromSaySquadCmd && !cmd.empty() && cmd[0] == ';')
		cmd = trimLowerChat(cmd.c_str() + 1);
	if (cmd.empty())
		return;
	// Debounce duplicate same-tick / forwarding-plugin dispatches (e.g. SquadControl
	// forwarding say_team ;revive -> say_squad revive in the same tick).
	const std::string dedupeKey = isSquadChat ? (std::string("squad:") + cmd) : cmd;
	if (!s_humanChatDebouncer.shouldAccept(userId, dedupeKey.c_str(), gpGlobals->tickcount, now))
		return;

	// 1. Vehicle handover chat command (works in ANY non-CV vehicle).
	if (rcbot_empires_vehicle_human_handover.GetBool() &&
		EmpiresHumanFeel::IsVehicleHandoverChatCommand(cmd.c_str()))
	{
		const int vehIdx = EmpiresVehiclePlayerVehicle(nullptr, speaker);
		if (vehIdx > 0)
		{
			EmpiresRequestVehicleHandover(vehIdx, userId, now);
			RCBOT_DIAG("[RCBOT2] human-chat vehicle-handover userid=%d veh=%d text=%s\n",
				userId, vehIdx, cmd.c_str());
		}
		return;
	}

	// 2. !sl / /sl — queue immediate squad leader handoff to this human.
	if (cmd == "!sl" || cmd == "/sl" || cmd == "sl")
	{
		int slot = 0;
		for (int i = 0; i < 8; ++i)
		{
			if (s_queuedSlRequests[i].expiresAt <= now ||
				(s_queuedSlRequests[i].team == team && s_queuedSlRequests[i].humanUserId == userId))
			{
				slot = i;
				break;
			}
		}
		s_queuedSlRequests[slot] = { team, userId, now + 8.0f };
		RCBOT_DIAG("[RCBOT2] human-chat sl-request userid=%d team=%d\n", userId, team);
		return;
	}

	// 3. revive / !revive — ONLY in squad chat (SquadControl Plus: `say_squad` or `say_team ;...`).
	if (rcbot_empires_chat_revive.GetBool() && isSquadReviveCmd)
	{
		int slot = -1;
		for (int i = 0; i < 8; ++i)
		{
			if (s_queuedReviveRequests[i].expiresAt > now &&
				s_queuedReviveRequests[i].team == team &&
				s_queuedReviveRequests[i].humanUserId == userId)
			{
				slot = i;
				break;
			}
		}
		if (slot >= 0)
		{
			s_queuedReviveRequests[slot].expiresAt = now + 20.0f;
			s_queuedReviveRequests[slot].viaSaySquadCmd = fromSaySquadCmd;
		}
		else
		{
			slot = 0;
			for (int i = 0; i < 8; ++i)
			{
				if (s_queuedReviveRequests[i].expiresAt <= now)
				{
					slot = i;
					break;
				}
			}
			QueuedHumanReviveRequest fresh;
			fresh.team = team;
			fresh.humanUserId = userId;
			fresh.squad = 0;
			fresh.expiresAt = now + 20.0f;
			fresh.viaSaySquadCmd = fromSaySquadCmd;
			s_queuedReviveRequests[slot] = fresh;
		}
		RCBOT_DIAG("[RCBOT2] human-chat revive-request userid=%d team=%d channel=%s\n",
			userId, team, fromSaySquadCmd ? "say_squad" : "team-semicolon");
		return;
	}

	// 4. ammo / !ammo / need ammo — trigger infantry ammo request directly (pure state update).
	if (cmd == "ammo" || cmd == "!ammo" || cmd == "/ammo" || cmd == "need ammo" || cmd == "ammo box")
	{
		EmpiresRecordInfantryAmmoCall(speaker);
		RCBOT_DIAG("[RCBOT2] human-chat ammo-request userid=%d team=%d\n", userId, team);
	}
}

void EmpiresRecordHumanCommKickVote(edict_t* voter)
{
	if (!rcbot_empires_vote_follow_humans.GetBool() || voter == nullptr || voter->IsFree() ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr)
		return;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(voter);
	if (info == nullptr || !info->IsConnected() || info->IsHLTV() || !EmpiresIsHuman(voter))
		return;
	const int team = info->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	const float now = gpGlobals->curtime;
	const int uid = engine->GetPlayerUserId(voter);
	const int activeCommanderUid = SyncCommKickVoteCommander(team, now, true);
	if (activeCommanderUid <= 0)
		return;
	int eligibleHumans = 0;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* p = engine->PEntityOfEntIndex(i);
		IPlayerInfo* pi = p != nullptr && !p->IsFree() ? playerinfomanager->GetPlayerInfo(p) : nullptr;
		if (pi != nullptr && pi->IsConnected() && !pi->IsHLTV() && EmpiresIsHuman(p) &&
			pi->GetTeamIndex() == team)
			++eligibleHumans;
	}
	if (s_commVote[team].recordHumanVote(uid, activeCommanderUid, eligibleHumans, now))
	{
		RCBOT_DIAG("[RCBOT2] comm-vote-follow triggered team=%d cmd=%d seat_epoch=%llu human_votes=%d eligible_humans=%d holdoff=90s\n",
			team, activeCommanderUid,
			static_cast<unsigned long long>(s_commVote[team].seatEpoch),
			s_commVote[team].count, eligibleHumans);
	}
}

bool EmpiresIsCommVoteOutHoldoff(int team, float now)
{
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	(void)SyncCommKickVoteCommander(team, now, false);
	return s_commVote[team].isHoldoffActive(now);
}

bool CBotEmpires::isFollowingBotSquadLeader() const
{
	if (!rcbot_empires_bot_squad_cohesion.GetBool() || !rcbot_bots_form_squads.GetBool() ||
		m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsFakeClient() ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr)
		return false;
	if (hasActiveHumanCommanderOrder() || hasActiveEmpiresMoveAnchor())
		return false;
	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;
	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	const int myUserId = engine->GetPlayerUserId(m_pEdict);
	if (leaderUserId <= 0 || leaderUserId == myUserId || EmpiresIsHumanUserId(leaderUserId))
		return false;
	edict_t* leader = CBotGlobals::playerByUserId(leaderUserId);
	IPlayerInfo* leaderInfo = leader != nullptr && !leader->IsFree() ?
		playerinfomanager->GetPlayerInfo(leader) : nullptr;
	if (leaderInfo == nullptr || !leaderInfo->IsConnected() || leaderInfo->IsObserver() ||
		leaderInfo->GetTeamIndex() != team)
		return false;
	const bool leaderAlive = !leaderInfo->IsDead() && leaderInfo->GetHealth() > 0 &&
		!EmpiresPlayerLifeStateDead(leader);
	bool commanderFlag = false;
	const bool leaderInCv = CEmpiresMod::readCommanderFlag(leader, commanderFlag) && commanderFlag;
	const bool followerBusy = empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 ||
		m_commanderEntry.stage != 0 || m_commanderBuild.stage != 0 ||
		m_buildAssign.stage > 0 || EmpiresIsEngibot(m_pEdict);
	return RCBotEmpiresLeadActuation::ShouldFollowBotSquadLeader(
		true, false, false, true, leaderAlive, leaderInCv, false, false, false, followerBusy);
}

bool CBotEmpires::handleEmpiresFollowBotSquadLeader(const bool regroupOnly)
{
	if (!isFollowingBotSquadLeader() || !isAlive() || m_pSchedules == nullptr)
		return false;
	const int team = m_pPlayerInfo->GetTeamIndex();
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;
	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	edict_t* leader = leaderUserId > 0 ? CBotGlobals::playerByUserId(leaderUserId) : nullptr;
	if (leader == nullptr || leader->IsFree())
		return false;
	const Vector leaderOrigin = CBotGlobals::entityOrigin(leader);
	// Skip following if leader is an Engineer building near own CV and we are not an Engineer.
	if (!isEmpiresEngineerClass())
	{
		CBot* leaderBot = CBots::getBotPointer(leader);
		if (leaderBot != nullptr)
		{
			const char* cvCls = team == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
					std::strcmp(e->GetClassName(), cvCls) == 0)
				{
					if ((leaderOrigin - CBotGlobals::entityOrigin(e)).Length2D() < 2500.0f &&
						static_cast<CBotEmpires*>(leaderBot)->m_buildAssign.stage > 0)
						return false;
					break;
				}
			}
		}
	}
	const Vector origin = getOrigin();
	const float distToLeader = (leaderOrigin - origin).Length2D();
	if (regroupOnly && distToLeader <= 520.0f)
		return false;
	// Bounded offset 160-300 HU around leader: when squad doctrine is enabled, stagger Breachers
	// abreast/forward-flank and Overwatch 200-300 HU rear-flank to prevent stacking on the same point.
	const int entIdx = engine->IndexOfEdict(m_pEdict);
	Vector desiredSpot;
	const EmpiresSquadDoctrine::InfantryDoctrineProfile followDoc = getEmpiresInfantryDoctrine();
	if (followDoc.role != EmpiresSquadDoctrine::InfantryRole::NEUTRAL)
	{
		Vector leaderFwd(1.0f, 0.0f, 0.0f);
		IPlayerInfo* lInfo = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(leader) : nullptr;
		if (lInfo != nullptr)
			AngleVectors(lInfo->GetAbsAngles(), &leaderFwd, nullptr, nullptr);
		float offX = 0.0f, offY = 0.0f;
		EmpiresSquadDoctrine::ComputeSquadFollowOffset(followDoc, leaderFwd.x, leaderFwd.y, offX, offY);
		desiredSpot = leaderOrigin + Vector(offX, offY, 0.0f);
	}
	else
	{
		const float angle = static_cast<float>((entIdx % 6) * 60) * 0.01745329f;
		const float radius = 180.0f + static_cast<float>((entIdx % 3) * 45);
		desiredSpot = leaderOrigin + Vector(std::cos(angle) * radius, std::sin(angle) * radius, 0.0f);
	}
	const float now = gpGlobals->curtime;
	if (entIdx <= 0 || entIdx >= RCBOT_MAXPLAYERS)
		return false;
	if (distToLeader > 340.0f || (desiredSpot - origin).Length2D() > 200.0f)
	{
		// Defensive mapchange / curtime rollback guard (TODO 51): never leave a bot frozen
		// behind a stale future timestamp from a previous map.
		if (s_botFollowNextNavAt[entIdx] > now + 30.0f)
			s_botFollowNextNavAt[entIdx] = 0.0f;
		const bool idle = m_pSchedules->isEmpty() && !hasActiveNavigationIntent();
		if (now >= s_botFollowNextNavAt[entIdx] &&
			(idle || (desiredSpot - s_botFollowLastGoal[entIdx]).Length2D() > 260.0f))
		{
			s_botFollowNextNavAt[entIdx] = now + 1.5f;
			s_botFollowLastGoal[entIdx] = desiredSpot;
			cancelNavigationAttempt("follow-bot-sl");
			m_pSchedules->freeMemory();
			if (RCBotNavMesh::IsLoaded())
			{
				// On narrow bridges/ramps (e.g. emp_rainbowroad_b4), a radial offset can fall off
				// the walkable mesh; fall back to the leader's own position before giving up.
				if (!requestNavigation(desiredSpot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0) &&
					!requestNavigation(leaderOrigin, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
				{
					return false;
				}
			}
			else
			{
				m_pSchedules->addFront(new CBotGotoOriginSched(desiredSpot));
			}
		}
		// Never block lower-priority tasks (goal-roam, build, repair) when no follow route is active.
		return !m_pSchedules->isEmpty() || hasActiveNavigationIntent();
	}
	return false;
}

void CBotEmpires::tickEmpiresBotSquadLeaderPowers()
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsHLTV() || engine == nullptr || helpers == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr)
		return;
	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	const int entIdx = engine->IndexOfEdict(m_pEdict);
	if (entIdx <= 0 || entIdx >= RCBOT_MAXPLAYERS)
		return;
	const float now = gpGlobals->curtime;

	// 1. Follow human comm-kick vote (bound to current Commander seat epoch; 0x64c530).
	const int activeCommanderUid = SyncCommKickVoteCommander(team, now, false);
	if (rcbot_empires_vote_follow_humans.GetBool() &&
		!EmpiresIsHuman(m_pEdict) &&
		s_commVote[team].shouldBotFollowVote(s_botLastCommVoteToken[entIdx], activeCommanderUid, now))
	{
		helpers->ClientCommand(m_pEdict, "emp_kick_commander\n");
		RCBOT_DIAG("[RCBOT2] comm-vote-follow bot-voted userid=%d team=%d cmd=%d seat_epoch=%llu\n",
			engine->GetPlayerUserId(m_pEdict), team, activeCommanderUid,
			static_cast<unsigned long long>(s_commVote[team].seatEpoch));
	}

	int squad = -1;
	int position = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return;
	(void)readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position);

	// 2. Process queued human !sl request immediately if we are the bot squad leader.
	if (position == 0)
	{
		for (int i = 0; i < 8; ++i)
		{
			QueuedHumanSlRequest& req = s_queuedSlRequests[i];
			if (req.expiresAt <= now || req.team != team)
				continue;
			edict_t* human = CBotGlobals::playerByUserId(req.humanUserId);
			int humanSquad = 0;
			if (human == nullptr || human->IsFree() ||
				!readEmpiresEntityIntProperty(human, "m_iSquad", humanSquad) || humanSquad != squad)
				continue;
			char cmd[64] = {};
			snprintf(cmd, sizeof(cmd), "emp_make_lead %d\n", engine->IndexOfEdict(human));
			helpers->ClientCommand(m_pEdict, cmd);
			RCBOT_DIAG("[RCBOT2] human-chat sl-handoff from=%d to=%d squad=%d\n",
				engine->GetPlayerUserId(m_pEdict), req.humanUserId, squad);
			req.expiresAt = 0.0f;
			return;
		}
	}

	if (!isAlive())
		return;

	// 3. Process queued human squad-chat `revive` request if we are a living Engineer in that squad.
	if (rcbot_empires_chat_revive.GetBool() && isEmpiresEngineerClass())
	{
		const int myUid = engine->GetPlayerUserId(m_pEdict);
		for (int i = 0; i < 8; ++i)
		{
			QueuedHumanReviveRequest& req = s_queuedReviveRequests[i];
			if (req.expiresAt <= now || req.team != team)
				continue;

			if (req.restorePending)
			{
				if (req.squad != squad || req.promotedEngUserId != myUid)
					continue;
				if (!RCBotEmpiresVacancyRevive::RestoreGateOpen(now, req.reviveFiredAt))
					continue;
				if (position == 0 && req.restoreToUserId > 0)
				{
					edict_t* restoreTarget = CBotGlobals::playerByUserId(req.restoreToUserId);
					int rSq = 0;
					if (restoreTarget != nullptr && !restoreTarget->IsFree() &&
						readEmpiresEntityIntProperty(restoreTarget, "m_iSquad", rSq) && rSq == squad)
					{
						char cmd[64] = {};
						snprintf(cmd, sizeof(cmd), "emp_make_lead %d\n", engine->IndexOfEdict(restoreTarget));
						helpers->ClientCommand(m_pEdict, cmd);
						RCBOT_DIAG("[RCBOT2] human-chat revive-restore from=%d to=%d squad=%d\n",
							myUid, req.restoreToUserId, squad);
					}
				}
				req = QueuedHumanReviveRequest();
				continue;
			}

			edict_t* human = CBotGlobals::playerByUserId(req.humanUserId);
			IPlayerInfo* humanInfo = human != nullptr && !human->IsFree() ?
				playerinfomanager->GetPlayerInfo(human) : nullptr;
			int humanSquad = 0;
			const bool humanConnected = humanInfo != nullptr && humanInfo->IsConnected() &&
				!humanInfo->IsHLTV() && humanInfo->GetTeamIndex() == team;
			const bool humanSameSquad = humanConnected &&
				readEmpiresEntityIntProperty(human, "m_iSquad", humanSquad) &&
				RCBotEmpiresVacancyRevive::IsReadableSquadMember(
					humanInfo->IsConnected(), humanInfo->IsHLTV(),
					humanInfo->GetTeamIndex(), team, humanSquad, squad, humanInfo->IsObserver());
			if (!humanConnected)
			{
				req = QueuedHumanReviveRequest();
				continue;
			}
			if (!humanSameSquad)
				continue;
			req.squad = squad;

			int driverEngUid = -1;
			bool driverIsLeader = false;
			int actualPos0LeaderUid = -1;
			bool actualPos0LeaderIsHuman = false;
			bool actualPos0LeaderAlive = false;
			int deadCount = 0;
			int sqPts = -1;
			bool ptsKnown = false;
			for (int piIdx = 1; piIdx <= gpGlobals->maxClients; ++piIdx)
			{
				edict_t* m = engine->PEntityOfEntIndex(piIdx);
				IPlayerInfo* mi = m != nullptr && !m->IsFree() ? playerinfomanager->GetPlayerInfo(m) : nullptr;
				if (mi == nullptr)
					continue;
				int mSq = 0;
				if (!readEmpiresEntityIntProperty(m, "m_iSquad", mSq) ||
					!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
						mi->IsConnected(), mi->IsHLTV(),
						mi->GetTeamIndex(), team, mSq, squad, mi->IsObserver()))
					continue;
				const bool mAlive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
					mi->IsConnected(), mi->IsObserver(), mi->IsDead(),
					mi->GetHealth(), EmpiresPlayerLifeStateDead(m));
				int mPos = -1;
				if (readEmpiresEntityIntProperty(m, "m_iSquadPosition", mPos) && mPos == 0)
				{
					actualPos0LeaderUid = engine->GetPlayerUserId(m);
					actualPos0LeaderIsHuman = EmpiresIsHuman(m);
					actualPos0LeaderAlive = mAlive;
				}
				int mPts = -1;
				if (!ptsKnown && readEmpiresEntityIntProperty(m, "m_iEmpSquadXP", mPts) && mPts >= 0)
				{
					sqPts = mPts;
					ptsKnown = true;
				}
				if (!mAlive)
				{
					++deadCount;
					continue;
				}
				if (EmpiresIsHuman(m))
					continue;
				CBot* mb = CBots::getBotPointer(m);
				if (mb == nullptr)
					continue;
				int clsId = -1;
				bool d1 = false, d2 = false;
				const char* pName = nullptr;
				if (!readEmpiresClass(m, clsId, d1, d2, pName) || clsId != EMP_CLASS_ENGINEER)
					continue;
				const int mUid = engine->GetPlayerUserId(m);
				const bool mLead = (mPos == 0);
				if (driverEngUid < 0 || (mLead && !driverIsLeader) || (mLead == driverIsLeader && mUid < driverEngUid))
				{
					driverEngUid = mUid;
					driverIsLeader = mLead;
				}
			}
			if (driverEngUid != myUid)
				continue;

			const int leaderUid = actualPos0LeaderUid;
			RCBotEmpiresVacancyRevive::ChatReviveInput cin;
			cin.requesterConnected = humanConnected;
			cin.requesterSameSquad = humanSameSquad;
			cin.requesterAlive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
				humanInfo->IsConnected(), humanInfo->IsObserver(), humanInfo->IsDead(),
				humanInfo->GetHealth(), EmpiresPlayerLifeStateDead(human));
			cin.deadSquadCount = deadCount;
			cin.pointsKnown = ptsKnown;
			cin.squadPoints = sqPts;
			cin.hasLivingEngineer = true;
			cin.engineerIsLeader = (position == 0);
			cin.leaderExists = (leaderUid > 0);
			cin.leaderIsHuman = actualPos0LeaderIsHuman;
			cin.leaderAlive = actualPos0LeaderAlive;
			cin.requesterUserId = req.humanUserId;
			cin.leaderUserId = leaderUid;
			const RCBotEmpiresVacancyRevive::ChatReviveDecision dec =
				RCBotEmpiresVacancyRevive::EvaluateChatRevive(cin);

			if (dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::DROP_ALIVE ||
				dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::DROP_INVALID ||
				dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::BLOCKED_HUMAN_LEADER)
			{
				RCBOT_DIAG("[RCBOT2] human-chat revive-drop userid=%d squad=%d reason=%s\n",
					req.humanUserId, squad,
					dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::DROP_ALIVE ? "alive" :
					(dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::BLOCKED_HUMAN_LEADER ? "human-leader-active" : "invalid"));
				req = QueuedHumanReviveRequest();
			}
			else if (dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::FIRE_NOW)
			{
				helpers->ClientCommand(m_pEdict, "emp_menu_command 48 1\n");
				RCBOT_DIAG("[RCBOT2] human-chat revive-fired userid=%d squad=%d pts=%d cost=%d dead=%d restore=%d\n",
					myUid, squad, sqPts, dec.requiredCost, dec.deadCount, req.restoreToUserId);
				s_botSquadPowerCooldownUntil[entIdx] = now + 32.0f;
				if (req.restoreToUserId > 0)
				{
					req.restorePending = true;
					req.promotedEngUserId = myUid;
					req.reviveFiredAt = now;
					req.expiresAt = now + 8.0f;
				}
				else
				{
					req = QueuedHumanReviveRequest();
				}
			}
			else if (dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::PROMOTE_ENGINEER)
			{
				edict_t* leaderEdict = CBotGlobals::playerByUserId(leaderUid);
				if (leaderEdict != nullptr && !leaderEdict->IsFree() && !g_empiresLeadActuationActive)
				{
					const bool leaderIsHuman = EmpiresIsHuman(leaderEdict);
					req.promotedEngUserId = myUid;
					if (leaderIsHuman)
						req.restoreToUserId = leaderUid;
					if (now >= req.lastPromoteAt + 1.5f)
					{
						req.lastPromoteAt = now;
						if (leaderIsHuman)
						{
							char cmd[64] = {};
							snprintf(cmd, sizeof(cmd), "emp_make_lead %d\n", engine->IndexOfEdict(m_pEdict));
							if (EmpiresDispatchServerClientCommand(leaderEdict, cmd))
							{
								RCBOT_DIAG("[RCBOT2] human-chat revive-promote-human from=%d to=%d squad=%d pts=%d cost=%d dead=%d\n",
									leaderUid, myUid, squad, sqPts, dec.requiredCost, dec.deadCount);
							}
						}
						else
						{
							(void)requestEmpiresSquadLeadActuation(leaderUid, myUid);
							RCBOT_DIAG("[RCBOT2] human-chat revive-promote-bot from=%d to=%d squad=%d pts=%d cost=%d dead=%d\n",
								leaderUid, myUid, squad, sqPts, dec.requiredCost, dec.deadCount);
						}
					}
				}
			}
			else if (dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::WAIT_POINTS)
			{
				if (!req.repliedNeedPts || req.lastRepliedNeed != dec.requiredCost ||
					req.lastRepliedDead != dec.deadCount)
				{
					req.repliedNeedPts = true;
					req.lastRepliedNeed = dec.requiredCost;
					req.lastRepliedDead = dec.deadCount;
					char msg[96] = {};
					if (req.viaSaySquadCmd)
						snprintf(msg, sizeof(msg), "say_squad Revive: %d/%d points, %d dead\n",
							ptsKnown ? sqPts : 0, dec.requiredCost, dec.deadCount);
					else
						snprintf(msg, sizeof(msg), "say_team ;Revive: %d/%d points, %d dead\n",
							ptsKnown ? sqPts : 0, dec.requiredCost, dec.deadCount);
					helpers->ClientCommand(m_pEdict, msg);
					RCBOT_DIAG("[RCBOT2] human-chat revive-wait userid=%d squad=%d pts=%d cost=%d dead=%d\n",
						myUid, squad, ptsKnown ? sqPts : 0, dec.requiredCost, dec.deadCount);
				}
			}
		}
	}

	// 4. Wave 9 autonomous bot Squad Leader powers (2.5 s cadence, 32 s cooldown, 4-pt human reserve).
	if (!rcbot_empires_bot_squad_powers.GetBool() || position != 0 ||
		g_vacancyTransaction.active || EmpiresChatReviveBlocksHumanLeadHandoff(team, squad, now))
		return;
	if (now < s_botNextSquadPowerAt[entIdx] || now < s_botSquadPowerCooldownUntil[entIdx])
		return;
	s_botNextSquadPowerAt[entIdx] = now + 2.5f;

	int sqPts = 0;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iEmpSquadXP", sqPts) || sqPts < 2)
		return;

	bool humanInSquad = false;
	int deadCount = 0;
	int hurtNearby = 0;
	const Vector myOrigin = getOrigin();
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* p = engine->PEntityOfEntIndex(i);
		IPlayerInfo* pi = p != nullptr && !p->IsFree() ? playerinfomanager->GetPlayerInfo(p) : nullptr;
		if (pi == nullptr)
			continue;
		int mSq = -1;
		if (!readEmpiresEntityIntProperty(p, "m_iSquad", mSq) ||
			!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
				pi->IsConnected(), pi->IsHLTV(),
				pi->GetTeamIndex(), team, mSq, squad, pi->IsObserver()))
			continue;
		if (EmpiresIsHuman(p))
			humanInSquad = true;
		const bool alive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
			pi->IsConnected(), pi->IsObserver(), pi->IsDead(),
			pi->GetHealth(), EmpiresPlayerLifeStateDead(p));
		if (!alive)
			++deadCount;
		else if (pi->GetHealth() < 75 && (CBotGlobals::entityOrigin(p) - myOrigin).Length2D() <= 900.0f)
			++hurtNearby;
	}
	const int reserve = humanInSquad ? 4 : 0;
	const bool inCombat = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr;
	int classId = m_iDesiredClass;
	bool classDesired = false, classDesiredKnown = false;
	const char* classProp = nullptr;
	(void)readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classProp);

	const char* fireCmd = nullptr;
	if (classId == EMP_CLASS_ENGINEER)
	{
		if (deadCount >= 2 && sqPts >= 4)
			fireCmd = "emp_menu_command 48 1\n"; // Revive
		else if (hurtNearby >= 2 && sqPts >= 6 + reserve)
			fireCmd = "emp_menu_command 49 1\n"; // Instant Heal
	}
	else if (classId == EMP_CLASS_RIFLEMAN)
	{
		if (inCombat && sqPts >= 4 + reserve)
			fireCmd = "emp_menu_command 49 1\n"; // Armor
		else if (inCombat && sqPts >= 2 + reserve)
			fireCmd = "emp_menu_command 48 1\n"; // Charge
	}
	else if (classId == EMP_CLASS_GRENADIER)
	{
		if (inCombat && sqPts >= 4 + reserve)
			fireCmd = "emp_menu_command 48 1\n"; // Damage
	}
	else if (classId == EMP_CLASS_SCOUT)
	{
		if (sqPts >= 2 + reserve)
			fireCmd = "emp_menu_command 48 1\n"; // Recon
	}
	if (fireCmd != nullptr)
	{
		helpers->ClientCommand(m_pEdict, fireCmd);
		s_botSquadPowerCooldownUntil[entIdx] = now + 32.0f;
		RCBOT_DIAG("[RCBOT2] squad-power fired userid=%d class=%d squad=%d pts=%d cmd=%s",
			engine->GetPlayerUserId(m_pEdict), classId, squad, sqPts, fireCmd);
	}
}

bool CBotEmpires::handleEmpiresSquadGoal()
{
	if (m_pEdict == nullptr ||
		m_pPlayerInfo == nullptr || m_pController == nullptr ||
		m_pSchedules == nullptr || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsObserver() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0 || !rcbot_bots_form_squads.GetBool())
	{
		return false;
	}

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	int squad = -1;
	int position = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) ||
		!readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position) ||
		squad <= 0)
	{
		return false;
	}

	EmpiresSquadGoalState* pGoal = empSquadGoalState(team, squad);
	if (pGoal == nullptr)
		return false;

	const int currentUserId = engine->GetPlayerUserId(m_pEdict);
	if (currentUserId <= 0)
		return false;

	const int electedLeaderUserId = findEmpiresSquadLeader(team, squad);
	// Wave 2: human-led squad -> follow the human squadleader loosely offset instead of creating
	// a bot-owned random waypoint goal.
	if (electedLeaderUserId > 0 && EmpiresIsHumanUserId(electedLeaderUserId))
	{
		if (pGoal->active)
		{
			if (getRecoveryEpisodeIdentity().IsActive() &&
				getRecoveryEpisodeIdentity().domain == RCBotRecovery::Domain::SQUAD)
				endEmpiresRecoveryEpisode("DOMAIN_INVALID");
			pGoal->active = false;
		}
		return handleEmpiresFollowHumanSquadLeader(false);
	}
	// Wave 9: pure-bot squad follower stays in formation with bot squadleader.
	if (rcbot_empires_bot_squad_cohesion.GetBool() &&
		electedLeaderUserId > 0 && electedLeaderUserId != currentUserId &&
		handleEmpiresFollowBotSquadLeader(false))
	{
		return true;
	}
	if (pGoal->active && electedLeaderUserId < 0)
	{
		if (getRecoveryEpisodeIdentity().IsActive() &&
			getRecoveryEpisodeIdentity().domain == RCBotRecovery::Domain::SQUAD)
			endEmpiresRecoveryEpisode("DOMAIN_INVALID");
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad-goal=cleared reason=human-owner-or-no-live-bot-leader team=%d squad=%d generation=%d",
			team, squad, pGoal->generation);
		pGoal->active = false;
	}

	if (pGoal->active && electedLeaderUserId > 0 &&
		pGoal->leaderUserId != electedLeaderUserId)
	{
		const int previousLeaderUserId = pGoal->leaderUserId;
		pGoal->leaderUserId = electedLeaderUserId;
		++pGoal->generation;
		EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_RECOVERY", nullptr,
			"reason=leader-changed;new-leader-from-public-squad-state");
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad-goal=recovery reason=leader-changed team=%d squad=%d previous_leader_userid=%d new_leader_userid=%d generation=%d source=public-sendprop",
			team, squad, previousLeaderUserId, electedLeaderUserId,
			pGoal->generation);
	}

	const bool currentScheduleIsGoto =
		m_pSchedules->isCurrentSchedule(SCHED_GOTO_ORIGIN);
	if (!pGoal->active)
	{
		if (getRecoveryEpisodeIdentity().IsActive() &&
			getRecoveryEpisodeIdentity().domain == RCBotRecovery::Domain::SQUAD)
			endEmpiresRecoveryEpisode("DOMAIN_INVALID");
		if (m_squad.goalTaskIssued)
		{
			if (currentScheduleIsGoto)
			{
				m_pSchedules->freeMemory();
				if (m_pNavigator != nullptr)
					m_pNavigator->clear();
			}
			resetEmpiresSquadGoalState();
		}

		if (electedLeaderUserId <= 0 ||
			countEmpiresSquadBots(team, squad) < 2 ||
			currentUserId != electedLeaderUserId)
		{
			return false;
		}

		if (!m_pSchedules->isEmpty() && !currentScheduleIsGoto)
			return false;

		CWaypoint* pGoalWaypoint = CWaypoints::randomWaypointGoal(-1);
		if (pGoalWaypoint == nullptr)
			return false;

		pGoal->active = true;
		pGoal->team = team;
		pGoal->squad = squad;
		pGoal->leaderUserId = electedLeaderUserId;
		pGoal->waypoint = CWaypoints::getWaypointIndex(pGoalWaypoint);
		pGoal->origin = pGoalWaypoint->getOrigin();
		++pGoal->generation;
		if (pGoal->generation <= 0)
			pGoal->generation = 1;
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad-goal=created team=%d squad=%d leader_userid=%d generation=%d waypoint=%d shared=(%.1f %.1f %.1f) members=%d source=public-sendprop",
			team, squad, pGoal->leaderUserId, pGoal->generation,
			pGoal->waypoint, pGoal->origin.x, pGoal->origin.y,
			pGoal->origin.z, countEmpiresSquadBots(team, squad));
	}

	if (!pGoal->active)
		return false;

	const bool localGoalGenerationMatches = m_squad.goalTaskIssued &&
		m_squad.goalGeneration == pGoal->generation;
	if (localGoalGenerationMatches && m_squad.goalReached)
		return true;

	if (m_squad.goalTaskIssued && !localGoalGenerationMatches)
	{
		if (!m_pSchedules->isEmpty() && !currentScheduleIsGoto)
		{
			resetEmpiresSquadGoalState();
			return false;
		}
		if (!m_pSchedules->isEmpty())
			m_pSchedules->freeMemory();
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();
		resetEmpiresSquadGoalState();
	}

	if (m_squad.goalTaskIssued &&
		m_squad.goalGeneration == pGoal->generation)
	{
		if (!m_pSchedules->isEmpty() && !currentScheduleIsGoto)
		{
			resetEmpiresSquadGoalState();
			return false;
		}
		if (!m_pSchedules->isEmpty())
			return true;

		const float targetDistance = distanceFrom(m_squad.goalTarget);
		if (targetDistance <= 96.0f)
		{
			if (currentUserId == pGoal->leaderUserId)
			{
					EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_REACHED",
						nullptr, "role=leader;shared-goal-complete");
					endEmpiresRecoveryEpisode("SUCCESS");
				logger->Log(LogLevel::INFO,
					"Empires gameplay squad-goal=reached role=leader owner_userid=%d team=%d squad=%d generation=%d waypoint=%d distance=%.1f",
					currentUserId, team, squad, pGoal->generation,
					pGoal->waypoint, targetDistance);
				pGoal->active = false;
				resetEmpiresSquadGoalState();
				return false;
			}

				m_squad.goalReached = true;
				EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_REACHED", nullptr,
					"role=follower;holding-shared-goal");
				endEmpiresRecoveryEpisode("SUCCESS");
			logger->Log(LogLevel::INFO,
				"Empires gameplay squad-goal=reached role=follower owner_userid=%d team=%d squad=%d leader_userid=%d generation=%d distance=%.1f holding=1",
				currentUserId, team, squad, pGoal->leaderUserId,
				pGoal->generation, targetDistance);
			return true;
		}

		if (m_squad.goalRecoveryAttempts >= 2)
		{
			// The practical shared goal remains authoritative while its local
			// schedule is being rebuilt. Establish the passive identity before
			// observing the bounded failure so this event and the immediately
			// repeated SQUAD_GOAL_SHARED event share one episode.
			const std::string squadSubject = "team=" + std::to_string(team) +
				";squad=" + std::to_string(squad) + ";waypoint=" +
				std::to_string(pGoal->waypoint);
			m_recovery.squadTeam = team;
			m_recovery.squad = squad;
			m_recovery.squadGeneration = pGoal->generation;
			m_recovery.squadWaypoint = pGoal->waypoint;
			ensureEmpiresRecoveryEpisode(RCBotRecovery::Domain::SQUAD,
				squadSubject.c_str(),
				static_cast<std::uint64_t>(pGoal->generation),
				"squad-goal-recovery-failed");
			EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_RECOVERY", nullptr,
				"reason=route-empty-too-far;bounded-retries-exhausted");
			EmpiresAnalysis::CorrelateNavigationSignal(this,
				RCBotNavigationExperience::Signal::SQUAD_RECOVERY_FAILED);
			observeEmpiresRecoveryDomainExhausted(
				"squad-recovery-exhausted");
			logger->Log(LogLevel::WARN,
				"Empires gameplay squad-goal=recovery-failed owner_userid=%d team=%d squad=%d generation=%d waypoint=%d distance=%.1f retries=%d",
				currentUserId, team, squad, pGoal->generation,
				pGoal->waypoint, targetDistance,
				m_squad.goalRecoveryAttempts);
			resetEmpiresSquadGoalState();
			return false;
		}

		++m_squad.goalRecoveryAttempts;
		EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_RECOVERY", nullptr,
			"reason=route-empty-too-far;retrying-existing-shared-goal");
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad-goal=recovery owner_userid=%d team=%d squad=%d generation=%d waypoint=%d distance=%.1f retry=%d route=existing-CFindPathTask+CMoveToTask",
			currentUserId, team, squad, pGoal->generation, pGoal->waypoint,
			targetDistance, m_squad.goalRecoveryAttempts);
	}

	const bool canReplaceCurrentSchedule = m_pSchedules->isEmpty() ||
		m_pSchedules->isCurrentSchedule(SCHED_GOTO_ORIGIN);
	if (!canReplaceCurrentSchedule)
		return false;
	if (!m_pSchedules->isEmpty())
		m_pSchedules->freeMemory();
	if (m_pNavigator != nullptr)
		m_pNavigator->clear();

	const Vector offset = position == 1 ? Vector(96.0f, 0.0f, 0.0f) :
		position == 2 ? Vector(-96.0f, 0.0f, 0.0f) :
		position == 3 ? Vector(0.0f, 96.0f, 0.0f) :
		position == 4 ? Vector(0.0f, -96.0f, 0.0f) : vec3_origin;
	const Vector target = pGoal->origin + offset;
	CBotSchedule* pSchedule = new CBotSchedule();
	pSchedule->addTask(new CFindPathTask(pGoal->waypoint, LOOK_WAYPOINT));
	pSchedule->addTask(new CMoveToTask(target));
	pSchedule->addTask(new CBotWaitTask(8.0f));
	pSchedule->setID(SCHED_GOTO_ORIGIN);
	m_pSchedules->addFront(pSchedule);

	m_squad.goalTaskIssued = true;
	m_squad.goalReached = false;
	m_squad.goalGeneration = pGoal->generation;
	m_squad.goalWaypoint = pGoal->waypoint;
	m_squad.goalLeaderUserId = pGoal->leaderUserId;
	m_squad.goalOrigin = pGoal->origin;
	m_squad.goalTarget = target;
	m_recovery.squadTeam = team;
	m_recovery.squad = squad;
	m_recovery.squadGeneration = pGoal->generation;
	m_recovery.squadWaypoint = pGoal->waypoint;
	const std::string squadSubject = "team=" + std::to_string(team) +
		";squad=" + std::to_string(squad) + ";waypoint=" +
		std::to_string(pGoal->waypoint);
	ensureEmpiresRecoveryEpisode(RCBotRecovery::Domain::SQUAD,
		squadSubject.c_str(), static_cast<std::uint64_t>(pGoal->generation),
		"squad-goal-shared");
	const char* role = currentUserId == pGoal->leaderUserId ? "leader" : "follower";
	char detail[512] = {};
	snprintf(detail, sizeof(detail),
		"role=%s;leader_userid=%d;squad=%d;generation=%d;waypoint=%d;shared-goal;spacing=96",
		role, pGoal->leaderUserId, squad, pGoal->generation, pGoal->waypoint);
	EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_SHARED", nullptr, detail);
	logger->Log(LogLevel::INFO,
		"Empires gameplay squad-goal=started role=%s owner_userid=%d team=%d squad=%d leader_userid=%d generation=%d waypoint=%d shared=(%.1f %.1f %.1f) offset=(%.1f %.1f %.1f) target=(%.1f %.1f %.1f) spacing=96 route=existing-CFindPathTask+CMoveToTask+CBotWaitTask",
		role, currentUserId, team, squad, pGoal->leaderUserId,
		pGoal->generation, pGoal->waypoint, pGoal->origin.x,
		pGoal->origin.y, pGoal->origin.z, offset.x, offset.y, offset.z,
		target.x, target.y, target.z);
	return true;
}


void CBotEmpires::tickEmpiresDeadSquadLeadership()
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsHLTV() || engine == nullptr || helpers == nullptr || gpGlobals == nullptr)
		return;

	if (g_empiresLeadActuationActive && !g_vacancyTransaction.active)
		(void)pollEmpiresSquadLeadActuation();

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	int squad = -1;
	int position = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0 ||
		!readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position) || position != 0)
		return;

	const float now = gpGlobals->curtime;
	for (int i = 0; i < 8; ++i)
	{
		QueuedHumanSlRequest& req = s_queuedSlRequests[i];
		if (req.expiresAt <= now || req.team != team)
			continue;
		edict_t* human = CBotGlobals::playerByUserId(req.humanUserId);
		int humanSquad = 0;
		if (human == nullptr || human->IsFree() ||
			!readEmpiresEntityIntProperty(human, "m_iSquad", humanSquad) || humanSquad != squad)
			continue;
		char cmd[64] = {};
		snprintf(cmd, sizeof(cmd), "emp_make_lead %d\n", engine->IndexOfEdict(human));
		helpers->ClientCommand(m_pEdict, cmd);
		RCBOT_DIAG("[RCBOT2] human-chat sl-handoff from=%d to=%d squad=%d dead=%d\n",
			engine->GetPlayerUserId(m_pEdict), req.humanUserId, squad, isAlive() ? 0 : 1);
		req.expiresAt = 0.0f;
		return;
	}

	tickEmpiresSquadLeadershipPolicy();
}

