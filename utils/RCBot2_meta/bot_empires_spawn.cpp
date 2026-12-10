// Split from bot_empires.cpp: spawn selection, normal spawn lifecycle, startGame,
// freeMapMemory, revive get-up, and human commander guard/move-anchor helpers.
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
	bool readConfiguredEmpiresSpawnId(const int team, int& spawnId)
	{
		spawnId = -1;
		if (filesystem == nullptr || gpGlobals == nullptr ||
			(team != EMP_TEAM_NF && team != EMP_TEAM_BE))
		{
			return false;
		}

		const char* mapName = gpGlobals->mapname.ToCStr();
		if (mapName == nullptr || mapName[0] == '\0')
		{
			return false;
		}

		char filename[512] = {};
		CBotGlobals::buildFileName(filename, "emp_map_spawnpoints", BOT_CONFIG_FOLDER, "ini");
		std::fstream spawnFile(filename, std::fstream::in);
		if (!spawnFile)
		{
			return false;
		}

		CRCBotKeyValueList spawnConfig;
		spawnConfig.parseFile(spawnFile);

		char key[128] = {};
		snprintf(key, sizeof(key), "%s_%s", mapName,
			team == EMP_TEAM_NF ? "nf" : "be");
		int configuredId = -1;
		if (!spawnConfig.getInt(key, &configuredId) || configuredId < 0)
		{
			return false;
		}

		spawnId = configuredId;
		return true;
	}


	// Current Empires 2.39.4 command tuples (scripts/emp_classes.txt + emp_weapons.txt,
	// 1-indexed), applied in the verified order: changeclass, changesidearm, changeprimary,
	// changegrenade, changeequipment. Variant 0 per (team, class) is the original baseline;
	// additional variants give class diversity (TODO 5.25) including Rifleman stickies (3.23)
	// and Scout sniper/shotgun roles.
	constexpr EmpiresLoadoutSpec kEmpiresNormalLoadouts[] =
	{
		// NF Scout: SMG2+StickyStun, RangedRifle+Concussive, SMG2+StickyStun (no SMG3 for bots)
		{ EMP_TEAM_NF, EMP_CLASS_SCOUT, 1, 4, 17, 20 },
		{ EMP_TEAM_NF, EMP_CLASS_SCOUT, 1, 7, 13, 20 },
		{ EMP_TEAM_NF, EMP_CLASS_SCOUT, 2, 4, 17, 20 },
		// NF Rifleman: Rifle+HE, 50cal+Sticky, HMG+Sticky
		{ EMP_TEAM_NF, EMP_CLASS_RIFLEMAN, 1, 6, 12, 21 },
		{ EMP_TEAM_NF, EMP_CLASS_RIFLEMAN, 1, 8, 16, 21 },
		{ EMP_TEAM_NF, EMP_CLASS_RIFLEMAN, 2, 9, 16, 21 },
		// NF Grenadier: 9mm/Buckshot + RPG + Mine + Detector
		{ EMP_TEAM_NF, EMP_CLASS_GRENADIER, 1, 10, 18, 22 },
		{ EMP_TEAM_NF, EMP_CLASS_GRENADIER, 2, 10, 18, 22 },
		// NF Engineer: SMG1, SMG2, SMG2 (no SMG3 for bots or EngiBots)
		{ EMP_TEAM_NF, EMP_CLASS_ENGINEER, 1, 3, 14, 19 },
		{ EMP_TEAM_NF, EMP_CLASS_ENGINEER, 1, 4, 14, 19 },
		{ EMP_TEAM_NF, EMP_CLASS_ENGINEER, 2, 4, 14, 19 },
		// BE Scout: SMG2+StickyStun, RangedRifle+Concussion, Shotgun+StickyStun
		{ EMP_TEAM_BE, EMP_CLASS_SCOUT, 23, 26, 38, 41 },
		{ EMP_TEAM_BE, EMP_CLASS_SCOUT, 23, 29, 34, 41 },
		{ EMP_TEAM_BE, EMP_CLASS_SCOUT, 46, 45, 38, 41 },
		// BE Rifleman: Rifle+HE, Carbine+Sticky, HMG+Sticky
		{ EMP_TEAM_BE, EMP_CLASS_RIFLEMAN, 23, 28, 33, 42 },
		{ EMP_TEAM_BE, EMP_CLASS_RIFLEMAN, 23, 27, 37, 42 },
		{ EMP_TEAM_BE, EMP_CLASS_RIFLEMAN, 46, 30, 37, 42 },
		// BE Grenadier: 9mm/MachinePistol + RPG + Mine + Detector
		{ EMP_TEAM_BE, EMP_CLASS_GRENADIER, 23, 31, 39, 43 },
		{ EMP_TEAM_BE, EMP_CLASS_GRENADIER, 46, 31, 39, 43 },
		// BE Engineer: SMG1, SMG2, Shotgun
		{ EMP_TEAM_BE, EMP_CLASS_ENGINEER, 23, 25, 35, 40 },
		{ EMP_TEAM_BE, EMP_CLASS_ENGINEER, 23, 26, 35, 40 },
		{ EMP_TEAM_BE, EMP_CLASS_ENGINEER, 46, 45, 35, 40 }
	};


	bool equalsIgnoreCase(const char* value, const char* expected)
	{
		if (value == nullptr || expected == nullptr)
			return false;

		while (*value != '\0' && *expected != '\0')
		{
			if (std::tolower(static_cast<unsigned char>(*value)) !=
				std::tolower(static_cast<unsigned char>(*expected)))
			{
				return false;
			}
			++value;
			++expected;
		}

		return *value == '\0' && *expected == '\0';
	}

	bool parseSpawnPointId(const char* value, int& spawnId)
	{
		if (value == nullptr || *value == '\0')
			return false;

		int parsed = 0;
		for (const char* cursor = value; *cursor != '\0'; ++cursor)
		{
			if (*cursor < '0' || *cursor > '9')
				return false;
			parsed = parsed * 10 + (*cursor - '0');
			if (parsed < 0)
				return false;
		}

		spawnId = parsed;
		return true;
	}

	const char* normalSpawnStateName(const EmpiresNormalSpawnState state)
	{
		switch (state)
		{
		case EmpiresNormalSpawnState::IDLE:
			return "IDLE";
		case EmpiresNormalSpawnState::SPAWNPOINT_REQUESTED:
			return "SPAWNPOINT_REQUESTED";
		case EmpiresNormalSpawnState::WAITING_FOR_RESPAWNABLE:
			return "WAITING_FOR_RESPAWNABLE";
		case EmpiresNormalSpawnState::ATTACK_FRAME_1:
			return "ATTACK_FRAME_1";
		case EmpiresNormalSpawnState::ATTACK_FRAME_2:
			return "ATTACK_FRAME_2";
		case EmpiresNormalSpawnState::RELEASE_FRAME:
			return "RELEASE_FRAME";
		case EmpiresNormalSpawnState::OBSERVING_RESULT:
			return "OBSERVING_RESULT";
		case EmpiresNormalSpawnState::COMPLETE:
			return "COMPLETE";
		case EmpiresNormalSpawnState::FAILED:
			return "FAILED";
		}

		return "UNKNOWN";
	}



} // namespace

	const EmpiresLoadoutSpec* findEmpiresNormalLoadout(const int team, const int classId, const int variantSeed)
	{
		const EmpiresLoadoutSpec* matches[4] = {};
		int count = 0;
		for (const EmpiresLoadoutSpec& loadout : kEmpiresNormalLoadouts)
		{
			if (loadout.team == team && loadout.classId == classId && count < 4)
				matches[count++] = &loadout;
		}
		if (count == 0)
			return nullptr;
		const int idx = variantSeed >= 0 ? (variantSeed % count) : 0;
		// Light machine guns only on request; the variant keeps its sticky grenades with the team's rifle.
		if (!rcbot_empires_lmg.GetBool() && (matches[idx]->primary == 9 || matches[idx]->primary == 30))
		{
			static EmpiresLoadoutSpec s_rifle;
			s_rifle = *matches[idx];
			s_rifle.primary = team == EMP_TEAM_NF ? 6 : 28;
			return &s_rifle;
		}
		return matches[idx];
	}

bool CBotEmpires::beginNormalRespawn()
{
	if ((!m_normalStart.deathEventPending &&
			m_normalStart.spawnState != EmpiresNormalSpawnState::COMPLETE) ||
		m_pEdict == nullptr || m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		(!m_normalStart.deathEventPending &&
			!m_pPlayerInfo->IsDead() && m_pPlayerInfo->GetHealth() > 0) ||
		engine == nullptr)
		return false;

	const int index = engine->IndexOfEdict(m_pEdict);
	const int userId = engine->GetPlayerUserId(m_pEdict);
	m_normalStart.deathEventPending = false;

	if (m_pSchedules != nullptr)
		m_pSchedules->freeMemory();
	if (m_pNavigator != nullptr)
		static_cast<CWaypointNavigator*>(m_pNavigator)->clear();

	m_footCombat.approachTarget = nullptr;
	m_footCombat.approachTaskIssued = false;
	m_footCombat.lastSpotTarget = nullptr;
	m_footCombat.nextSpotTime = 0.0f;
	m_footCombat.lastEnemyObscured = false;
	m_footCombat.lastEnemySearchActive = false;
	m_footCombat.lastEnemySearchTaskLogged = false;

	m_normalStart.spawnState = EmpiresNormalSpawnState::IDLE;
	m_normalStart.spawn = -1;
	m_normalStart.spawnExcludeId = -1;
	m_normalStart.spawnRetryCount = 0;
	m_normalStart.spawnRetryAfter = 0.0f;
	m_normalStart.spawnFrames = 0;
	m_normalStart.spawnDeadline = 0.0f;
	m_normalStart.spawnObserveDeadline = 0.0f;
	m_normalStart.spawnConfirmEarliestTime = 0.0f;
	m_normalStart.spawnExpectedIndex = -1;
	m_normalStart.spawnExpectedUserId = -1;
	m_normalStart.spawnExpectedEdict = nullptr;
	m_normalStart.spawnSelectionEdict = nullptr;
	m_normalStart.spawnEligibilityLogged = false;
	m_normalStart.spawnLastLifeStateKnown = false;
	m_normalStart.spawnLastLifeState = -1;
	m_normalStart.spawnLastTimerKnown = false;
	m_normalStart.spawnLastTimer = 0.0f;

	logger->Log(LogLevel::INFO,
		"Empires normal lifecycle=DEAD->RESPAWN_PREP index=%d userid=%d respawn_cycle=repeatable spawn_state=IDLE class_preserved=%d team_preserved=%d",
		index, userId, m_iDesiredClass,
		getTeam());
	return true;
}

bool CBotEmpires::isEmpiresSpawnCandidateStillValid(const int team, const int spawnId,
	const edict_t* spawnEdict, const char** outReason) const
{
	if (spawnId < 0 || servertools == nullptr || engine == nullptr || gpGlobals == nullptr)
	{
		if (outReason != nullptr) *outReason = "no-spawn-id";
		return false;
	}
	const char* classname = team == EMP_TEAM_NF ? "emp_info_player_nf" : "emp_info_player_imp";
	bool foundMatchingEntity = false;
	bool anyEnabled = false;
	Vector matchedOrigin = vec3_origin;

	for (CBaseEntity* entity = servertools->FirstEntity(); entity != nullptr;
		entity = servertools->NextEntity(entity))
	{
		IServerUnknown* unknown = reinterpret_cast<IServerUnknown*>(entity);
		IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
		const char* cls = net != nullptr ? net->GetClassName() : nullptr;
		if (e == nullptr || e->IsFree() || cls == nullptr || V_stricmp(cls, classname) != 0)
			continue;
		char rawId[32] = {};
		int candId = -1;
		if (!servertools->GetKeyValue(entity, "pointNumber", rawId, sizeof(rawId)) ||
			!parseSpawnPointId(rawId, candId) || candId != spawnId)
			continue;
		foundMatchingEntity = true;
		const bool enabled = EmpiresIsSpawnPointEnabled(entity);
		if (enabled)
		{
			anyEnabled = true;
			matchedOrigin = CBotGlobals::entityOrigin(e);
			break;
		}
	}

	if (!foundMatchingEntity || !anyEnabled)
	{
		if (outReason != nullptr)
			*outReason = !foundMatchingEntity ? "spawn-entity-gone" : "spawn-disabled";
		return false;
	}

	// If the cached edict pointer itself was freed and no longer valid, flag if different.
	if (spawnEdict != nullptr && spawnEdict->IsFree())
	{
		// Another spawn point with the same pointNumber is still enabled (e.g. multi-slot barracks);
		// keep checking the backing cap point / barracks below.
	}

	// Check capture point ownership if this spawn belongs to a map cap point.
	if (const CBotMod* mod = CBotGlobals::getCurrentMod(); mod != nullptr)
	{
		for (const CEmpiresMod::CapturePointObservation& pt :
			static_cast<const CEmpiresMod*>(mod)->getCapturePoints())
		{
			if (pt.pointIndexKnown && pt.pointIndex == spawnId &&
				pt.teamOwnerKnown && pt.teamOwner != team)
			{
				if (outReason != nullptr) *outReason = "cap-enemy";
				return false;
			}
		}
	}

	// Check any barracks at this spawn origin: must be friendly, alive, and fully built.
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* b = engine->PEntityOfEntIndex(i);
		if (b == nullptr || b->IsFree() || b->GetClassName() == nullptr)
			continue;
		const char* bcls = b->GetClassName();
		if (std::strstr(bcls, "barracks") == nullptr || std::strstr(bcls, "physbox") != nullptr)
			continue;
		const Vector bPos = CBotGlobals::entityOrigin(b);
		if ((bPos - matchedOrigin).Length2D() > 450.0f)
			continue;
		const int bTeam = CClassInterface::getTeam(b);
		int bHp = 0, bMaxHp = 0;
		const bool aliveHp = readEmpiresEntityIntProperty(b, "m_iHealth", bHp) && bHp > 0;
		readEmpiresEntityIntProperty(b, "m_iMaxHealth", bMaxHp);
		bool bBuilt = false;
		if (!readEmpiresEntityBoolProperty(b, "m_bFullyBuilt", bBuilt))
			bBuilt = bMaxHp <= 0 || bHp >= bMaxHp;
		bBuilt = bBuilt || (bMaxHp > 0 && bHp >= bMaxHp);
		if (!EmpiresBarracksExecution::IsCachedSpawnStillValid(true, true, bTeam == team, bBuilt, !aliveHp))
		{
			if (outReason != nullptr)
				*outReason = (bTeam != team) ? "barracks-enemy" : (!aliveHp ? "barracks-destroyed" : "barracks-unbuilt");
			return false;
		}
	}
	return true;
}

// Dead-state 1-second watchdog (Wave 1): checks while the bot is DEAD (never waiting for a live tick)
// whether the cached or server-desired spawn building was destroyed, unbuilt, disabled, or captured.
// If invalid, immediately re-selects a valid fallback spawn (own lane barracks -> other barracks ->
// spawn APC -> CV/base) via emp_spawn_select.
void CBotEmpires::tickEmpiresDeadSpawnValidation()
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		engine == nullptr || gpGlobals == nullptr || helpers == nullptr)
		return;
	if (!m_normalStart.teamStartComplete || !m_normalStart.classStartComplete || !m_normalStart.loadoutAccepted)
		return;
	if (EmpiresIsPreGameCountdown())
		return;

	int lifeState = -1;
	const bool lifeKnown = readEmpiresIntProperty(m_pEdict, "m_lifeState", lifeState);
	const bool isDead = m_pPlayerInfo->IsDead() || m_pPlayerInfo->GetHealth() <= 0 ||
		(lifeKnown && lifeState != LIFE_ALIVE);
	if (!isDead)
		return;

	const float now = gpGlobals->curtime;
	if (now < m_normalStart.deadSpawnValidateNext)
		return;
	m_normalStart.deadSpawnValidateNext = now + 1.0f;

	const int team = CClassInterface::getTeam(m_pEdict);
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;

	int serverDesiredSpawn = -1;
	readEmpiresIntProperty(m_pEdict, "m_iDesiredSpawn", serverDesiredSpawn);
	const int activeSpawnId = m_normalStart.spawn >= 0 ? m_normalStart.spawn : serverDesiredSpawn;

	const char* invalidReason = nullptr;
	bool needReselect = false;
	if (activeSpawnId < 0)
	{
		// Dead with no active spawn selected while stuck in COMPLETE/WAITING/OBSERVING.
		if (m_normalStart.spawnState != EmpiresNormalSpawnState::IDLE)
		{
			invalidReason = "no-spawn-selected";
			needReselect = true;
		}
	}
	else if (!isEmpiresSpawnCandidateStillValid(team, activeSpawnId, m_normalStart.spawnSelectionEdict, &invalidReason))
	{
		needReselect = true;
	}
	else if (serverDesiredSpawn >= 0 && serverDesiredSpawn != activeSpawnId &&
		!isEmpiresSpawnCandidateStillValid(team, serverDesiredSpawn, nullptr, &invalidReason))
	{
		needReselect = true;
	}

	if (!needReselect)
		return;

	const int prevExclude = m_normalStart.spawnExcludeId;
	if (activeSpawnId >= 0)
		m_normalStart.spawnExcludeId = activeSpawnId;

	int newSpawnId = -1;
	edict_t* newSpawnEdict = nullptr;
	if (!resolveEmpiresLiveSpawnId(team, newSpawnId, newSpawnEdict))
	{
		m_normalStart.spawnExcludeId = prevExclude;
		return;
	}

	char command[64];
	snprintf(command, sizeof(command), "emp_spawn_select %d\n", newSpawnId);
	void SetEmpiresRespawnGate(edict_t* e, float until);
	SetEmpiresRespawnGate(m_pEdict, 0.0f);
	helpers->ClientCommand(m_pEdict, command);

	RCBOT_DIAG("[RCBOT2] dead-spawn-reselect userid=%d team=%d old_spawn=%d new_spawn=%d reason=%s state=%s\n",
		engine->GetPlayerUserId(m_pEdict), team, activeSpawnId, newSpawnId,
		invalidReason != nullptr ? invalidReason : "invalid",
		normalSpawnStateName(m_normalStart.spawnState));

	m_normalStart.spawnState = EmpiresNormalSpawnState::SPAWNPOINT_REQUESTED;
	m_normalStart.spawn = newSpawnId;
	m_normalStart.spawnSelectionEdict = newSpawnEdict;
	m_normalStart.spawnEligibilityLogged = false;
	m_normalStart.spawnFrames = 0;
	m_normalStart.spawnDeadline = engine->Time() + kNormalSpawnSelectionTimeout;
	m_normalStart.spawnExpectedIndex = engine->IndexOfEdict(m_pEdict);
	m_normalStart.spawnExpectedUserId = engine->GetPlayerUserId(m_pEdict);
	m_normalStart.spawnExpectedEdict = m_pEdict;
	m_normalStart.spawnLastLifeStateKnown = false;
	m_normalStart.spawnLastLifeState = -1;
	m_normalStart.spawnLastTimerKnown = false;
	m_normalStart.spawnLastTimer = 0.0f;
}


bool CBotEmpires::readEmpiresClass(const edict_t* pEdict, int& classId,
	bool& classDesired, bool& classDesiredKnown, const char*& propertyName) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadPlayerClass(pEdict, classId, classDesired, classDesiredKnown, propertyName);
	classId = -1;
	classDesired = false;
	classDesiredKnown = false;
	propertyName = nullptr;

	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || servergamedll == nullptr)
		return false;

	const ServerClass* playerClass = UTIL_FindServerClass("CEmpPlayer");
	if (playerClass == nullptr || playerClass->m_pTable == nullptr)
		return false;

	// The property name is selected from the current public CEmpPlayer
	// SendTable. No binary offset or historical layout value is used.
	constexpr const char* propertyCandidates[] = { "m_iEmpClass", "m_iClass" };
	bool classReadable = false;
	for (const char* candidate : propertyCandidates)
	{
		SendProp* prop = UTIL_FindSendProp(playerClass->m_pTable, candidate);
		if (prop == nullptr || prop->GetType() != DPT_Int || prop->GetNumElements() != 1)
			continue;

		unsigned offset = 0;
		if (!UTIL_FindSendPropInfo(playerClass, candidate, &offset) || offset == 0)
			continue;

		CClassInterfaceValue value("CEmpPlayer", candidate, 0);
		value.findOffset();
		int* currentClass = value.getIntPointer(pCurrentEdict);
		if (currentClass == nullptr)
			continue;

		classId = *currentClass;
		propertyName = candidate;
		classReadable = true;
		break;
	}

	// Empires exposes whether a class change is pending separately from the
	// currently applied class. It is read only when the current public table
	// contains the verified scalar SendProp.
	SendProp* desiredProp = UTIL_FindSendProp(playerClass->m_pTable, "m_bEmpClassDesired");
	if (desiredProp != nullptr && desiredProp->GetType() == DPT_Int &&
		desiredProp->GetNumElements() == 1)
	{
		unsigned desiredOffset = 0;
		if (UTIL_FindSendPropInfo(playerClass, "m_bEmpClassDesired", &desiredOffset) && desiredOffset != 0)
		{
			CClassInterfaceValue desiredValue("CEmpPlayer", "m_bEmpClassDesired", 0);
			desiredValue.findOffset();
			bool* desired = desiredValue.getBoolPointer(pCurrentEdict);
			if (desired != nullptr)
			{
				classDesired = *desired;
				classDesiredKnown = true;
			}
		}
	}

	return classReadable;
}

bool CBotEmpires::resolveEmpiresLiveSpawnId(const int team, int& spawnId, edict_t*& spawnEdict) const
{
	spawnId = -1;
	spawnEdict = nullptr;
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
	{
		logger->Log(LogLevel::WARN,
			"Empires bootstrap spawn discovery rejected: unsupported team=%d", team);
		return false;
	}

	if (servertools == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires bootstrap spawn discovery unavailable: public IServerTools is null");
		return false;
	}

	// The live CEmpPlayer::GetDesiredSpawn() logic uses these lowercase names.
	// Enumeration is case-insensitive because report_entities canonicalizes them.
	const char* classname = team == EMP_TEAM_NF ? "emp_info_player_nf" : "emp_info_player_imp";
	int configuredSpawnId = -1;
	const bool hasConfiguredSpawnId = readConfiguredEmpiresSpawnId(team, configuredSpawnId);
	logger->Log(LogLevel::INFO,
		"Empires bootstrap spawn selection map=%s team=%d configured=%d spawn_id=%d",
		gpGlobals != nullptr ? gpGlobals->mapname.ToCStr() : "unavailable", team,
		hasConfiguredSpawnId ? 1 : 0, configuredSpawnId);
	if (!hasConfiguredSpawnId)
	{
		logger->Log(LogLevel::WARN,
			"Empires bootstrap spawn selection has no map/team override; using first live public candidate as fallback map=%s team=%d",
			gpGlobals != nullptr ? gpGlobals->mapname.ToCStr() : "unavailable", team);
	}
	CBaseEntity* pEntity = servertools->FirstEntity();
	if (pEntity == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires bootstrap spawn discovery unavailable: public IServerTools::FirstEntity returned null team=%d classname=%s",
			team, classname);
		return false;
	}

	struct SpawnCandidate
	{
		int id;
		edict_t* edict;
		Vector origin;
		bool enabled;
		int frontScore;
		float frontDist2D;
		bool isCapPoint;
	};
	std::vector<SpawnCandidate> candidates;

	// Front line: spawn groups share pointNumber with capture points, and on
	// linear maps the numbers follow the front (as_escort: BE holds 6, NF 1-5, NF
	// must spawn at 5). Score = numeric gap to the nearest point this team does
	// not own; groups without a capture point (base spawns, Commander-built
	// barracks, and APC spawns — CEmpTank::AddSpawnPoint 0x69d910 — TODO 5.24)
	// are ranked by situational rules:
	//   1. base-defense: own CV/main base under attack & Engineer/Grenadier -> closest to own CV
	//   2. vf-buyer: vehicle buyer -> closest to own VF
	//   3. apc: living friendly APC with active spawn -> APC spawn point
	//   4. forward-rax: closest to front (including Commander forward barracks)
	std::vector<int> foreignPoints;
	std::vector<int> knownPoints;
	std::vector<Vector> frontAnchors;
	if (const CBotMod* mod = CBotGlobals::getCurrentMod(); mod != nullptr)
		for (const CEmpiresMod::CapturePointObservation& point :
			static_cast<const CEmpiresMod*>(mod)->getCapturePoints())
		{
			if (point.pointIndexKnown)
			{
				knownPoints.push_back(point.pointIndex);
				if (point.teamOwnerKnown && point.teamOwner != team)
					foreignPoints.push_back(point.pointIndex);
			}
			if (point.originKnown && (!point.teamOwnerKnown || point.teamOwner != team))
				frontAnchors.push_back(point.origin);
		}
	edict_t* vfEdict = nullptr;
	Vector vfOrigin = vec3_origin;
	int vfIndex = -1;
	const bool hasOwnVf = findEmpiresVehicleFactory(team, vfEdict, vfOrigin, vfIndex);
	if (frontAnchors.empty() && engine != nullptr && gpGlobals != nullptr)
	{
		// Flagless maps (e.g. emp_crossroads): orient the front toward the enemy CV so
		// Commander forward barracks and front APCs beat the main base spawn.
		const int enemyTeamForFront = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
		const char* enemyCvCls = enemyTeamForFront == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cname = e->GetClassName();
			if (std::strcmp(cname, enemyCvCls) == 0)
			{
				frontAnchors.push_back(CBotGlobals::entityOrigin(e));
				break;
			}
			if (std::strcmp(cname, "emp_vehicle") == 0)
			{
				int vTeam = -1, vChassis = -1;
				if (readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) && vTeam == enemyTeamForFront &&
					readEmpiresEntityIntProperty(e, "m_iChassis", vChassis) && vChassis >= 14 && vChassis <= 16)
				{
					frontAnchors.push_back(CBotGlobals::entityOrigin(e));
					break;
				}
			}
		}
	}
	if (frontAnchors.empty() && hasOwnVf)
		frontAnchors.push_back(vfOrigin);

	auto dist2D = [](const Vector& a, const Vector& b)
	{
		const float dx = a.x - b.x;
		const float dy = a.y - b.y;
		return std::sqrt(dx * dx + dy * dy);
	};
	auto spawnFrontScore = [&](const int id)
	{
		if (foreignPoints.empty() || std::find(knownPoints.begin(), knownPoints.end(), id) == knownPoints.end())
			return 1 << 19;
		int best = 1 << 19;
		for (const int foreign : foreignPoints)
			best = (std::min)(best, std::abs(foreign - id));
		return best;
	};
	auto spawnFrontDist2D = [&](const Vector& pos)
	{
		if (frontAnchors.empty())
			return 1.0e9f;
		float best = 1.0e9f;
		for (const Vector& anchor : frontAnchors)
			best = (std::min)(best, dist2D(pos, anchor));
		return best;
	};

	while (pEntity != nullptr)
	{
		IServerUnknown* pUnknown = reinterpret_cast<IServerUnknown*>(pEntity);
		IServerNetworkable* pNetworkable = pUnknown != nullptr ? pUnknown->GetNetworkable() : nullptr;
		edict_t* pCandidateEdict = pNetworkable != nullptr ? pNetworkable->GetEdict() : nullptr;
		const char* candidateClassname = pNetworkable != nullptr ? pNetworkable->GetClassName() : nullptr;
		const bool classMatches = candidateClassname != nullptr &&
			equalsIgnoreCase(candidateClassname, classname);
		char rawSpawnId[32] = {};
		const bool hasPointNumber = classMatches && servertools->GetKeyValue(pEntity, "pointNumber",
			rawSpawnId, sizeof(rawSpawnId));
		int candidateId = -1;
		const bool validSpawnPoint = classMatches && hasPointNumber &&
			parseSpawnPointId(rawSpawnId, candidateId);

		// Portable CEmpSpawn::m_bEnabled check ("spawnEnabled" DataMap keyvalue, +0x354 fallback).
		bool enabled = validSpawnPoint && EmpiresIsSpawnPointEnabled(pEntity);
		if (enabled && pCandidateEdict != nullptr && !pCandidateEdict->IsFree())
		{
			const Vector candPos = CBotGlobals::entityOrigin(pCandidateEdict);
			// Verify any backing barracks at this spawn is friendly, alive, and fully built.
			for (int bi = gpGlobals->maxClients + 1; bi < gpGlobals->maxEntities; ++bi)
			{
				edict_t* b = engine->PEntityOfEntIndex(bi);
				if (b == nullptr || b->IsFree() || b->GetClassName() == nullptr)
					continue;
				const char* bcls = b->GetClassName();
				if (std::strstr(bcls, "barracks") == nullptr || std::strstr(bcls, "physbox") != nullptr)
					continue;
				if (dist2D(CBotGlobals::entityOrigin(b), candPos) > 400.0f)
					continue;
				int bTeam = CClassInterface::getTeam(b);
				int bHp = 0, bMaxHp = 0;
				const bool hpOk = readEmpiresEntityIntProperty(b, "m_iHealth", bHp) && bHp > 0;
				readEmpiresEntityIntProperty(b, "m_iMaxHealth", bMaxHp);
				bool bBuilt = false;
				if (!readEmpiresEntityBoolProperty(b, "m_bFullyBuilt", bBuilt))
					bBuilt = bMaxHp <= 0 || bHp >= bMaxHp;
				bBuilt = bBuilt || (bMaxHp > 0 && bHp >= bMaxHp);
				if (!EmpiresBarracksExecution::IsCachedSpawnStillValid(true, true, bTeam == team, bBuilt, !hpOk))
				{
					enabled = false;
					break;
				}
			}
		}
		logger->Log(LogLevel::INFO,
			"Empires bootstrap spawn discovery team=%d classname=%s candidate_class=%s index=%d pointNumber=%s valid=%d enabled=%d",
			team, classname, candidateClassname != nullptr ? candidateClassname : "unavailable",
			pCandidateEdict != nullptr && engine != nullptr ? engine->IndexOfEdict(pCandidateEdict) : -1,
			hasPointNumber ? rawSpawnId : "unavailable", validSpawnPoint ? 1 : 0, enabled ? 1 : 0);

		const bool matchesConfiguredSpawn = !hasConfiguredSpawnId || candidateId == configuredSpawnId;
		if (validSpawnPoint && matchesConfiguredSpawn && pCandidateEdict != nullptr && !pCandidateEdict->IsFree())
		{
			const Vector pos = CBotGlobals::entityOrigin(pCandidateEdict);
			const bool isCap = std::find(knownPoints.begin(), knownPoints.end(), candidateId) != knownPoints.end();
			candidates.push_back({ candidateId, pCandidateEdict, pos, enabled,
				spawnFrontScore(candidateId), spawnFrontDist2D(pos), isCap });
		}

		pEntity = servertools->NextEntity(pEntity);
	}

	if (candidates.empty())
	{
		if (hasConfiguredSpawnId)
		{
			logger->Log(LogLevel::ERROR,
				"Empires bootstrap spawn selection configured point not live map=%s team=%d spawn_id=%d",
				gpGlobals != nullptr ? gpGlobals->mapname.ToCStr() : "unavailable", team,
				configuredSpawnId);
		}
		return false;
	}

	// Check if any enabled candidate exists outside m_iNormalSpawnExcludeId.
	bool hasEnabledNonExcluded = false;
	for (const SpawnCandidate& c : candidates)
	{
		if (c.enabled && (m_normalStart.spawnExcludeId < 0 || c.id != m_normalStart.spawnExcludeId))
		{
			hasEnabledNonExcluded = true;
			break;
		}
	}

	// Gather situational context: own CV, base-under-attack, and living friendly APCs.
	const int enemyTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
	const char* ownCvClass = team == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
	bool ownCvKnown = false;
	Vector ownCvOrigin = vec3_origin;
	std::vector<Vector> ownBaseAnchors;
	std::vector<Vector> friendlyApcOrigins;
	if (engine != nullptr && gpGlobals != nullptr)
	{
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cname = e->GetClassName();
			if (!ownCvKnown && std::strcmp(cname, ownCvClass) == 0)
			{
				ownCvOrigin = CBotGlobals::entityOrigin(e);
				ownCvKnown = true;
				ownBaseAnchors.push_back(ownCvOrigin);
			}
			else if (std::strcmp(cname, "emp_vehicle") == 0)
			{
				int vTeam = -1, vChassis = -1;
				if (readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) && vTeam == team &&
					readEmpiresEntityIntProperty(e, "m_iChassis", vChassis))
				{
					if (!ownCvKnown && vChassis >= 14 && vChassis <= 16)
					{
						ownCvOrigin = CBotGlobals::entityOrigin(e);
						ownCvKnown = true;
						ownBaseAnchors.push_back(ownCvOrigin);
					}
					else if ((vChassis == 1 || vChassis == 9) &&
						EmpiresVehicleAlive(const_cast<CBotEmpires*>(this), e))
					{
						int health = 0, maxHealth = 0;
						const bool hasHp = readEmpiresEntityIntProperty(e, "m_iHealth", health);
						const bool hasMax = readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHealth);
						const bool healthyEnough = !hasHp || health <= 0 ? true :
							(!hasMax || maxHealth <= 0 || health * 100 >= maxHealth * 35);
						if (healthyEnough)
							friendlyApcOrigins.push_back(CBotGlobals::entityOrigin(e));
					}
				}
			}
		}
	}
	if (hasOwnVf)
		ownBaseAnchors.push_back(vfOrigin);

	bool baseUnderAttack = false;
	if (!ownBaseAnchors.empty() && engine != nullptr && gpGlobals != nullptr)
	{
		for (int i = 1; i <= gpGlobals->maxClients && !baseUnderAttack; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			IPlayerInfo* info = e != nullptr && !e->IsFree() && playerinfomanager != nullptr ?
				playerinfomanager->GetPlayerInfo(e) : nullptr;
			if (info == nullptr || info->IsDead() || info->IsObserver() || info->GetHealth() <= 0 ||
				info->GetTeamIndex() != enemyTeam)
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			for (const Vector& base : ownBaseAnchors)
				if (dist2D(at, base) < 2200.0f)
				{
					baseUnderAttack = true;
					break;
				}
		}
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && !baseUnderAttack; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
				std::strcmp(e->GetClassName(), "emp_vehicle") != 0)
				continue;
			int vTeam = -1;
			if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) || vTeam != enemyTeam ||
				!EmpiresVehicleAlive(const_cast<CBotEmpires*>(this), e))
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			for (const Vector& base : ownBaseAnchors)
				if (dist2D(at, base) < 2500.0f)
				{
					baseUnderAttack = true;
					break;
				}
		}
	}

	const bool isDefenderClass = (m_iDesiredClass == EMP_CLASS_ENGINEER || m_iDesiredClass == EMP_CLASS_GRENADIER);
	const bool wantVfSpawn = !baseUnderAttack && hasOwnVf &&
		m_iDesiredClass != EMP_CLASS_ENGINEER && EmpiresBotWantsVfSpawn(this, team);

	auto candidateUsable = [&](const SpawnCandidate& c)
	{
		if (hasEnabledNonExcluded)
			return c.enabled && (m_normalStart.spawnExcludeId < 0 || c.id != m_normalStart.spawnExcludeId);
		return true;
	};

	const SpawnCandidate* chosen = nullptr;
	const char* reason = (m_normalStart.spawnExcludeId >= 0) ? "fallback" : "forward-rax";

	// Rule 0: the spawn kill-spawn chose just before the kill (TODO 5.28, bot_empires_team_director.cpp).
	if (!hasConfiguredSpawnId && m_killSpawn.id >= 0)
	{
		if (gpGlobals != nullptr && gpGlobals->curtime <= m_killSpawn.idUntil)
			for (const SpawnCandidate& c : candidates)
				if (c.id == m_killSpawn.id && c.enabled && candidateUsable(c))
				{
					chosen = &c;
					reason = "kill-spawn";
					break;
				}
		m_killSpawn.missed = chosen == nullptr;
		m_killSpawn.id = -1;
	}

	// Rule 0b: Lawliet APC rush crew spawns at the Lawliet APC or rally/VF anchor.
	if (chosen == nullptr && !hasConfiguredSpawnId && engine != nullptr && m_pEdict != nullptr)
	{
		Vector lawlietAnchor;
		int lawlietApc = -1;
		const int lawlietClient = engine->IndexOfEdict(m_pEdict);
		if (EmpiresLawlietWantsSpawnAnchor(team, lawlietClient, lawlietAnchor, lawlietApc))
		{
			if (lawlietApc > 0 && gpGlobals != nullptr && lawlietApc > gpGlobals->maxClients &&
				lawlietApc < gpGlobals->maxEntities)
			{
				edict_t* apcEdict = engine->PEntityOfEntIndex(lawlietApc);
				if (apcEdict != nullptr && !apcEdict->IsFree())
				{
					const Vector apcPos = CBotGlobals::entityOrigin(apcEdict);
					float bestDistFront = 1.0e9f;
					for (const SpawnCandidate& c : candidates)
					{
						if (!candidateUsable(c) || !c.enabled || c.isCapPoint)
							continue;
						if (dist2D(c.origin, apcPos) >= 350.0f)
							continue;
						if (chosen == nullptr || c.frontDist2D < bestDistFront)
						{
							chosen = &c;
							bestDistFront = c.frontDist2D;
						}
					}
					if (chosen != nullptr)
						reason = "lawliet-apc";
				}
			}
			if (chosen == nullptr)
			{
				float bestDist = 1.0e9f;
				for (const SpawnCandidate& c : candidates)
				{
					if (!candidateUsable(c))
						continue;
					const float d = dist2D(c.origin, lawlietAnchor);
					if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
						(c.enabled == chosen->enabled && d < bestDist))
					{
						chosen = &c;
						bestDist = d;
					}
				}
				if (chosen != nullptr)
					reason = "lawliet-rally";
			}
		}
	}

	// Rule 1a: team director base alert (TODO 5.8 / user feedback 04.12.): defenders always spawn near
	// the threatened asset; unassigned engineers only get pulled when the CV or core base (<= 3500 HU
	// from CV) is threatened so distant refinery hits do not drain forward barracks spawns.
	if (chosen == nullptr && !hasConfiguredSpawnId && engine != nullptr)
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		const int client = engine->IndexOfEdict(m_pEdict);
		const bool hasAssignedLane = board != nullptr && board->flanks &&
			client > 0 && client < EmpiresTeamDirector::kMaxClients &&
			board->flank[client] != EmpiresTeamDirector::FLANK_NONE;
		if (board != nullptr && board->phase == EmpiresTeamDirector::PHASE_BASE_ALERT && board->alert.valid() &&
			client > 0 && client < EmpiresTeamDirector::kMaxClients)
		{
			const Vector anchor(board->alert.pos[0], board->alert.pos[1], board->alert.pos[2]);
			const bool isDefenseRole = board->role[client] == EmpiresTeamDirector::ROLE_DEFENSE;
			const bool alertIsCoreBase = std::strcmp(board->alert.kind, "cv") == 0 ||
				(ownCvKnown && dist2D(anchor, ownCvOrigin) <= 3500.0f) ||
				(!ownCvKnown && std::strcmp(board->alert.kind, "refinery") != 0);
			if (EmpiresBarracksExecution::ShouldBaseAlertPullSpawn(
				isDefenseRole, m_iDesiredClass == EMP_CLASS_ENGINEER, hasAssignedLane, alertIsCoreBase,
				board->baseSiege))
			{
				float bestDist = 1.0e9f;
				for (const SpawnCandidate& c : candidates)
				{
					if (!candidateUsable(c) || !c.enabled)
						continue;
					const float d = dist2D(c.origin, anchor);
					if (chosen == nullptr || d < bestDist)
					{
						chosen = &c;
						bestDist = d;
					}
				}
				if (chosen != nullptr)
					reason = "base-alert";
			}
		}
	}

	// Rule 1b (TODO 63): Finished own building below 50% HP -> owning lane squad & lane engineer
	// spawn at the nearest enabled spawn (e.g. that forward barracks itself or an adjacent APC/barracks)
	// to defend and repair it.
	if (chosen == nullptr && !hasConfiguredSpawnId && !wantVfSpawn && engine != nullptr)
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		const int client = engine->IndexOfEdict(m_pEdict);
		if (board != nullptr)
		{
			if (const EmpiresTeamDirector::Goal* ld = EmpiresTeamDirector::LaneBuildingDefendGoal(*board, client))
			{
				const Vector anchor(ld->pos[0], ld->pos[1], ld->pos[2]);
				float bestDist = 1.0e9f;
				for (const SpawnCandidate& c : candidates)
				{
					if (!candidateUsable(c) || !c.enabled)
						continue;
					const float d = dist2D(c.origin, anchor);
					if (chosen == nullptr || d < bestDist)
					{
						chosen = &c;
						bestDist = d;
					}
				}
				if (chosen != nullptr)
				{
					reason = "lane-defend-building";
					RCBOT_DIAG("[RCBOT2] spawn-select lane-defend-building userid=%d lane=%s building=%s:%d spawn_id=%d dist=%.0f\n",
						engine->GetPlayerUserId(m_pEdict), EmpiresTeamDirector::FlankName(board->flank[client]),
						ld->kind, ld->entity, chosen->id, bestDist);
				}
			}
		}
	}

	// Rule 1: Base defense (CV or base buildings under attack, Defense role or unassigned Engineer/Grenadier).
	if (chosen == nullptr && !hasConfiguredSpawnId && baseUnderAttack && isDefenderClass && !ownBaseAnchors.empty())
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		const int client = engine != nullptr ? engine->IndexOfEdict(m_pEdict) : -1;
		const bool hasAssignedLane = board != nullptr && board->flanks &&
			client > 0 && client < EmpiresTeamDirector::kMaxClients &&
			board->flank[client] != EmpiresTeamDirector::FLANK_NONE;
		const bool isDefenseRole = board != nullptr && client > 0 && client < EmpiresTeamDirector::kMaxClients &&
			board->role[client] == EmpiresTeamDirector::ROLE_DEFENSE;
		if (!hasAssignedLane || isDefenseRole)
		{
			const Vector& anchor = ownCvKnown ? ownCvOrigin : ownBaseAnchors.front();
			float bestDist = 1.0e9f;
			for (const SpawnCandidate& c : candidates)
			{
				if (!candidateUsable(c))
					continue;
				const float d = dist2D(c.origin, anchor);
				if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
					(c.enabled == chosen->enabled && d < bestDist))
				{
					chosen = &c;
					bestDist = d;
				}
			}
			if (chosen != nullptr)
				reason = "base-defense";
		}
	}

	// Rule 2: Vehicle buyer -> closest spawn to own VF.
	if (chosen == nullptr && !hasConfiguredSpawnId && wantVfSpawn && hasOwnVf)
	{
		float bestDist = 1.0e9f;
		for (const SpawnCandidate& c : candidates)
		{
			if (!candidateUsable(c))
				continue;
			const float d = dist2D(c.origin, vfOrigin);
			if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
				(c.enabled == chosen->enabled && d < bestDist))
			{
				chosen = &c;
				bestDist = d;
			}
		}
		if (chosen != nullptr)
			reason = "vf-buyer";
	}

	// Rule 2b (TODO 31 + Playtest 10.12.): With squad objectives/lanes active, spawn at the
	// enabled forward spawn on the bot's own lane (or closest to its squad's active director goal
	// when meaningfully closer than main base). Never pull a squad to a foreign flank's barracks.
	int botSpawnLane = EmpiresTeamDirector::FLANK_NONE;
	Vector enemyCvSpawnPos = vec3_origin;
	bool enemyCvSpawnKnown = false;
	const EmpiresTeamDirector::Goal* botSpawnDirGoal = nullptr;
	if (engine != nullptr && gpGlobals != nullptr)
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		const int client = engine->IndexOfEdict(m_pEdict);
		if (board != nullptr && client > 0 && client < EmpiresTeamDirector::kMaxClients)
		{
			if (board->flanks)
				botSpawnLane = board->flank[client];
			botSpawnDirGoal = EmpiresTeamDirector::GoalForRoam(*board, client);
		}
		if (ownCvKnown && botSpawnLane != EmpiresTeamDirector::FLANK_NONE)
		{
			const char* enemyCvClassLane = enemyTeam == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && !enemyCvSpawnKnown; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
					std::strcmp(e->GetClassName(), enemyCvClassLane) == 0)
				{
					enemyCvSpawnPos = CBotGlobals::entityOrigin(e);
					enemyCvSpawnKnown = true;
				}
			}
		}
	}
	if (chosen == nullptr && !hasConfiguredSpawnId && ownCvKnown && rcbot_empires_spawn_lane.GetBool() &&
		engine != nullptr && gpGlobals != nullptr)
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		if (board != nullptr && botSpawnLane != EmpiresTeamDirector::FLANK_NONE && enemyCvSpawnKnown)
		{
			const float h[3] = { ownCvOrigin.x, ownCvOrigin.y, ownCvOrigin.z };
			const float en[3] = { enemyCvSpawnPos.x, enemyCvSpawnPos.y, enemyCvSpawnPos.z };
			const bool hasGoalPos = botSpawnDirGoal != nullptr && botSpawnDirGoal->valid();
			const Vector goalPos = hasGoalPos
				? Vector(botSpawnDirGoal->pos[0], botSpawnDirGoal->pos[1], botSpawnDirGoal->pos[2])
				: vec3_origin;
			const float baseGoalDist = hasGoalPos ? dist2D(ownCvOrigin, goalPos) : 1.0e9f;
			float bestScore = 1.0e9f;
			for (const SpawnCandidate& c : candidates)
			{
				if (!candidateUsable(c) || !c.enabled || dist2D(c.origin, ownCvOrigin) < 2500.0f)
					continue;
				const float q[3] = { c.origin.x, c.origin.y, c.origin.z };
				const bool sameLane = EmpiresTeamDirector::FlankSideOfWithBounds(h, en, q, board->laneBounds) == botSpawnLane;
				const float goalDist = hasGoalPos ? dist2D(c.origin, goalPos) : c.frontDist2D;
				const bool muchCloserToGoal = hasGoalPos && goalDist + 2000.0f < baseGoalDist;
				if (!sameLane && !muchCloserToGoal)
					continue;
				const float score = hasGoalPos ? goalDist : c.frontDist2D;
				if (chosen == nullptr || score < bestScore)
				{
					chosen = &c;
					bestScore = score;
				}
			}
			if (chosen != nullptr)
			{
				reason = "lane";
				RCBOT_DIAG("[RCBOT2] spawn-select lane userid=%d lane=%d spawn_id=%d at=(%.0f %.0f) front=%.0f\n",
					engine->GetPlayerUserId(m_pEdict), botSpawnLane, chosen->id, chosen->origin.x, chosen->origin.y,
					chosen->frontDist2D);
			}
		}
	}

	// Rule 3: Living friendly APC with active spawn point -> infantry attacks from APC.
	// Note: when falling back from a destroyed start barracks (m_iNormalSpawnExcludeId >= 0),
	// prefer any other active friendly barracks before falling back to an APC or CV/base.
	if (chosen == nullptr && !hasConfiguredSpawnId && m_normalStart.spawnExcludeId >= 0)
	{
		std::vector<EmpiresBarracksExecution::SpawnFallbackCandidate> fb;
		const EmpiresTeamDirector::Board* fbBoard = EmpiresTeamDirectorBoard(team);
		const int fbClient = engine != nullptr && m_pEdict != nullptr ? engine->IndexOfEdict(m_pEdict) : -1;
		const int fbLane = fbBoard != nullptr && fbBoard->flanks && fbClient > 0 &&
			fbClient < EmpiresTeamDirector::kMaxClients ? fbBoard->flank[fbClient] : EmpiresTeamDirector::FLANK_NONE;
		Vector fbEnemyCv = vec3_origin;
		bool fbEnemyCvKnown = false;
		if (ownCvKnown && fbLane != EmpiresTeamDirector::FLANK_NONE && engine != nullptr && gpGlobals != nullptr)
		{
			const char* enemyCvClsFb = enemyTeam == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && !fbEnemyCvKnown; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
					std::strcmp(e->GetClassName(), enemyCvClsFb) == 0)
				{
					fbEnemyCv = CBotGlobals::entityOrigin(e);
					fbEnemyCvKnown = true;
				}
			}
		}
		std::vector<Vector> activeBarracksOrigins;
		if (engine != nullptr && gpGlobals != nullptr)
		{
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* b = engine->PEntityOfEntIndex(i);
				if (b == nullptr || b->IsFree() || b->GetClassName() == nullptr)
					continue;
				const char* bcls = b->GetClassName();
				if (std::strstr(bcls, "barracks") == nullptr || std::strstr(bcls, "physbox") != nullptr ||
					CClassInterface::getTeam(b) != team)
					continue;
				int bHp = 0, bMaxHp = 0;
				if (!readEmpiresEntityIntProperty(b, "m_iHealth", bHp) || bHp <= 0)
					continue;
				readEmpiresEntityIntProperty(b, "m_iMaxHealth", bMaxHp);
				bool bBuilt = false;
				if (!readEmpiresEntityBoolProperty(b, "m_bFullyBuilt", bBuilt))
					bBuilt = bMaxHp <= 0 || bHp >= bMaxHp;
				if (bBuilt || (bMaxHp > 0 && bHp >= bMaxHp))
					activeBarracksOrigins.push_back(CBotGlobals::entityOrigin(b));
			}
		}
		fb.reserve(candidates.size());
		for (const SpawnCandidate& c : candidates)
		{
			EmpiresBarracksExecution::SpawnFallbackCandidate fc;
			fc.spawnId = c.id;
			fc.enabled = c.enabled;
			fc.valid = c.enabled;
			fc.frontDistance = c.frontDist2D;
			for (const Vector& bp : activeBarracksOrigins)
			{
				if (dist2D(c.origin, bp) <= 450.0f)
				{
					fc.activeBarracks = true;
					if (ownCvKnown && fbEnemyCvKnown && fbLane != EmpiresTeamDirector::FLANK_NONE)
					{
						const float h[3] = { ownCvOrigin.x, ownCvOrigin.y, ownCvOrigin.z };
						const float en[3] = { fbEnemyCv.x, fbEnemyCv.y, fbEnemyCv.z };
						const float q[3] = { c.origin.x, c.origin.y, c.origin.z };
						if (EmpiresTeamDirector::FlankSideOfWithBounds(h, en, q, fbBoard->laneBounds) == fbLane)
							fc.ownLaneBarracks = true;
					}
					break;
				}
			}
			for (const Vector& apcPos : friendlyApcOrigins)
			{
				if (!c.isCapPoint && dist2D(c.origin, apcPos) < 350.0f)
				{
					fc.spawnApc = true;
					break;
				}
			}
			if (ownCvKnown && dist2D(c.origin, ownCvOrigin) < 3000.0f)
				fc.cvFallback = true;
			fb.push_back(fc);
		}
		const char* fbTier = nullptr;
		const int fbId = EmpiresBarracksExecution::SelectDeadFallbackSpawn(
			fb.data(), static_cast<int>(fb.size()), m_normalStart.spawnExcludeId, &fbTier);
		if (fbId >= 0)
		{
			for (const SpawnCandidate& c : candidates)
			{
				if (c.id == fbId && c.enabled)
				{
					chosen = &c;
					reason = fbTier != nullptr ? fbTier : "fallback";
					break;
				}
			}
		}
	}

	// Rule 3: Living friendly APC with active spawn point -> infantry attacks from APC.
	if (chosen == nullptr && !hasConfiguredSpawnId && !friendlyApcOrigins.empty())
	{
		float bestDistFront = 1.0e9f;
		for (const SpawnCandidate& c : candidates)
		{
			if (!candidateUsable(c) || !c.enabled || c.isCapPoint)
				continue;
			bool matchesApc = false;
			for (const Vector& apcPos : friendlyApcOrigins)
				if (dist2D(c.origin, apcPos) < 350.0f)
				{
					matchesApc = true;
					break;
				}
			if (!matchesApc)
				continue;
			if (chosen == nullptr || c.frontDist2D < bestDistFront)
			{
				chosen = &c;
				bestDistFront = c.frontDist2D;
			}
		}
		// A forward barracks clearly closer to the front beats an APC parked further
		// back (run 20261121-132349: APC spawn 13060 HU vs barracks ~10000 HU).
		// Test only (empires_test_exit_block 0 passenger): this respawn goes into the boxed APC.
		const bool testApcSpawn = g_exitBlockSpawnUserId >= 0 && g_exitBlockSpawnUserId == engine->GetPlayerUserId(m_pEdict);
		if (testApcSpawn)
			g_exitBlockSpawnUserId = -1;
		if (chosen != nullptr && !testApcSpawn)
			for (const SpawnCandidate& c : candidates)
				if (candidateUsable(c) && c.enabled && !c.isCapPoint && &c != chosen &&
					c.frontDist2D + 1500.0f < chosen->frontDist2D)
				{
					RCBOT_DIAG("[RCBOT2] spawn-select apc-yield userid=%d apc_id=%d apc_front=%.0f other_id=%d other_front=%.0f\n",
						engine->GetPlayerUserId(m_pEdict), chosen->id, chosen->frontDist2D, c.id, c.frontDist2D);
					chosen = nullptr;
					break;
				}
		if (chosen != nullptr)
			reason = "apc";
	}

	// Rule 4: Front-nearest valid spawn (including Commander forward barracks).
	// User feedback 04.12. + Playtest 10.12.: when >= 2 distinct forward barracks exist (>= 2500 HU
	// from CV, within 2000 HU of the foremost one), distribute unassigned bots across them by
	// squad/client. For lane-assigned bots with an active squad goal, never pick a foreign-flank
	// forward barracks that is farther from their squad goal than spawning at main base.
	if (chosen == nullptr)
	{
		const EmpiresTeamDirector::Board* r4Board = EmpiresTeamDirectorBoard(team);
		const bool filterForeignRax = ownCvKnown && enemyCvSpawnKnown && r4Board != nullptr &&
			botSpawnLane != EmpiresTeamDirector::FLANK_NONE &&
			botSpawnDirGoal != nullptr && botSpawnDirGoal->valid();
		const Vector r4GoalPos = filterForeignRax
			? Vector(botSpawnDirGoal->pos[0], botSpawnDirGoal->pos[1], botSpawnDirGoal->pos[2])
			: vec3_origin;
		const float r4BaseGoalDist = filterForeignRax ? dist2D(ownCvOrigin, r4GoalPos) : 1.0e9f;
		auto isForeignWorseBarracks = [&](const SpawnCandidate& c) -> bool {
			if (!filterForeignRax || c.isCapPoint || dist2D(c.origin, ownCvOrigin) < 2500.0f)
				return false;
			const float h[3] = { ownCvOrigin.x, ownCvOrigin.y, ownCvOrigin.z };
			const float en[3] = { enemyCvSpawnPos.x, enemyCvSpawnPos.y, enemyCvSpawnPos.z };
			const float q[3] = { c.origin.x, c.origin.y, c.origin.z };
			if (EmpiresTeamDirector::FlankSideOfWithBounds(h, en, q, r4Board->laneBounds) == botSpawnLane)
				return false;
			return dist2D(c.origin, r4GoalPos) + 1200.0f >= r4BaseGoalDist;
		};

		if (ownCvKnown && m_normalStart.spawnExcludeId < 0)
		{
			EmpiresBarracksExecution::ForwardSpawnOption fopts[16];
			int fcount = 0;
			for (const SpawnCandidate& c : candidates)
			{
				if (!candidateUsable(c) || isForeignWorseBarracks(c) || fcount >= 16)
					continue;
				EmpiresBarracksExecution::ForwardSpawnOption o;
				o.spawnId = c.id;
				o.frontDist2D = c.frontDist2D;
				o.cvDist2D = dist2D(c.origin, ownCvOrigin);
				o.isCapPoint = c.isCapPoint;
				o.enabled = c.enabled;
				fopts[fcount++] = o;
			}
			int mySquad = 0;
			(void)readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", mySquad);
			const int selKey = mySquad > 0 ? mySquad : (engine != nullptr ? engine->IndexOfEdict(m_pEdict) : 0);
			const int distId = EmpiresBarracksExecution::SelectDistributedForwardSpawn(fopts, fcount, selKey);
			if (distId >= 0)
			{
				for (const SpawnCandidate& c : candidates)
				{
					if (c.id == distId)
					{
						chosen = &c;
						reason = "forward-rax-spread";
						break;
					}
				}
			}
		}
		if (chosen == nullptr)
		{
			for (const SpawnCandidate& c : candidates)
			{
				if (!candidateUsable(c) || isForeignWorseBarracks(c))
					continue;
				if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
					(c.enabled == chosen->enabled && c.frontScore < chosen->frontScore) ||
					(c.enabled == chosen->enabled && c.frontScore == chosen->frontScore &&
						c.frontDist2D + 200.0f < chosen->frontDist2D))
				{
					chosen = &c;
				}
			}
			if (chosen == nullptr)
			{
				for (const SpawnCandidate& c : candidates)
				{
					if (!candidateUsable(c))
						continue;
					if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
						(c.enabled == chosen->enabled && c.frontScore < chosen->frontScore) ||
						(c.enabled == chosen->enabled && c.frontScore == chosen->frontScore &&
							c.frontDist2D + 200.0f < chosen->frontDist2D))
					{
						chosen = &c;
					}
				}
			}
			if (m_normalStart.spawnExcludeId >= 0)
				reason = "fallback";
			// Rule 4 also returns the main base spawn when nothing is further forward; name it
			// so the log does not claim a forward barracks.
			else if (chosen != nullptr && !chosen->isCapPoint && ownCvKnown &&
				dist2D(chosen->origin, ownCvOrigin) < 3000.0f)
				reason = "base";
		}
	}

	if (chosen == nullptr)
		return false;

	spawnId = chosen->id;
	spawnEdict = chosen->edict;
	int enabledCount = 0;
	std::string candidateIds;
	for (const SpawnCandidate& c : candidates)
	{
		if (c.enabled)
			++enabledCount;
		if (candidateIds.size() < 96)
		{
			char buf[24];
			snprintf(buf, sizeof(buf), "%s%d%s", candidateIds.empty() ? "" : ",", c.id, c.enabled ? "" : "x");
			candidateIds += buf;
		}
	}
	RCBOT_DIAG("[RCBOT2] spawn-select userid=%d team=%d class=%d reason=%s spawn_id=%d dist_front=%.0f cands=%zu enabled=%d apcs=%zu base_attack=%d ids=%s\n",
		m_pEdict != nullptr && engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
		team, m_iDesiredClass, reason, spawnId, chosen->frontDist2D, candidates.size(), enabledCount,
		friendlyApcOrigins.size(), baseUnderAttack ? 1 : 0, candidateIds.c_str());
	logger->Log(LogLevel::INFO,
		"Empires bootstrap spawn selection result map=%s team=%d spawn_id=%d source=%s reason=%s enabled=%d front_score=%d cap_points=%zu foreign=%zu",
		gpGlobals != nullptr ? gpGlobals->mapname.ToCStr() : "unavailable", team, spawnId,
		hasConfiguredSpawnId ? "config" : "first-live-fallback", reason, chosen->enabled ? 1 : 0,
		chosen->frontScore, knownPoints.size(), foreignPoints.size());
	return true;
}

bool CBotEmpires::submitNormalSpawnUserCmd(const int buttons, const char* phase)
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || gpGlobals == nullptr ||
		playerinfomanager == nullptr || g_pBotManager == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires normal spawnconfirm %s rejected: bot input interfaces unavailable",
			phase != nullptr ? phase : "unknown");
		return false;
	}

	IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(m_pEdict);
	IBotController* pController = g_pBotManager->GetBotController(m_pEdict);
	if (pInfo == nullptr || pController == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires normal spawnconfirm %s rejected: PlayerInfo=%s controller=%s",
			phase != nullptr ? phase : "unknown", pInfo != nullptr ? "available" : "null",
			pController != nullptr ? "available" : "null");
		return false;
	}

	const CBotCmd lastCommand = pInfo->GetLastUserCommand();
	const int commandNumber = lastCommand.command_number > 0 ?
		lastCommand.command_number + 1 : 1;

	CBotCmd userCommand;
	userCommand.command_number = commandNumber;
	userCommand.tick_count = gpGlobals->tickcount;
	// Match the already successful controller-probe spawn path: preserve the
	// actual last public view angles rather than the normal AI's cached angles.
	userCommand.viewangles = lastCommand.viewangles;
	userCommand.forwardmove = 0.0f;
	userCommand.sidemove = 0.0f;
	userCommand.upmove = 0.0f;
	userCommand.buttons = buttons;
	userCommand.impulse = 0;
	userCommand.weaponselect = 0;
	userCommand.weaponsubtype = 0;
	userCommand.random_seed = 0;
	userCommand.mousedx = 0;
	userCommand.mousedy = 0;
	userCommand.hasbeenpredicted = false;

	logger->Log(LogLevel::INFO,
		"Empires normal spawnconfirm submit phase=%s index=%d userid=%d edict=%p command_number=%d tick_count=%d buttons=0x%x forwardmove=0.0 sidemove=0.0 upmove=0.0",
		phase != nullptr ? phase : "unknown", engine->IndexOfEdict(m_pEdict),
		engine->GetPlayerUserId(m_pEdict), static_cast<void*>(m_pEdict),
		userCommand.command_number, userCommand.tick_count, userCommand.buttons);

	// Use the SDK2013 public bot-input interface. Normal bot movement is
	// suppressed by suppressBotThink() for the entire spawn state machine, so
	// this command is the only input submitted in these confirmation frames.
	pController->RunPlayerMove(&userCommand);
	cmd.Reset();
	cmd.command_number = commandNumber;
	cmd.viewangles = userCommand.viewangles;
	int entityButtons = -1;
	const bool entityButtonsKnown =
		readEmpiresEntityIntProperty(m_pEdict, "m_nButtons", entityButtons);
	int entityButtonsLast = -1;
	const bool entityButtonsLastKnown =
		readEmpiresEntityIntProperty(m_pEdict, "m_afButtonLast", entityButtonsLast);

	int afterLifeState = -1;
	const bool afterLifeStateKnown = readEmpiresIntProperty(
		m_pEdict, "m_lifeState", afterLifeState);
	int afterHealth = -1;
	IPlayerInfo* afterInfo = playerinfomanager->GetPlayerInfo(m_pEdict);
	const bool afterHealthKnown = afterInfo != nullptr;
	CBotCmd afterCommand;
	if (afterInfo != nullptr)
	{
		afterHealth = afterInfo->GetHealth();
		afterCommand = afterInfo->GetLastUserCommand();
	}
	logger->Log(LogLevel::INFO,
		"Empires normal spawnconfirm after phase=%s index=%d userid=%d life_state=%d life_state_known=%d health=%d lastcmd_number=%d lastcmd_tick=%d lastcmd_buttons=0x%x entity_buttons=0x%x entity_buttons_known=%d entity_buttons_last=0x%x entity_buttons_last_known=%d lastcmd_forward=%.1f lastcmd_side=%.1f lastcmd_up=%.1f viewangles=(%.1f %.1f %.1f)",
		phase != nullptr ? phase : "unknown", engine->IndexOfEdict(m_pEdict),
		engine->GetPlayerUserId(m_pEdict), afterLifeState, afterLifeStateKnown ? 1 : 0,
		afterHealth, afterCommand.command_number, afterCommand.tick_count,
		afterCommand.buttons, entityButtonsKnown ? entityButtons : -1,
		entityButtonsKnown ? 1 : 0, entityButtonsLastKnown ? entityButtonsLast : -1,
		entityButtonsLastKnown ? 1 : 0, afterCommand.forwardmove, afterCommand.sidemove,
		afterCommand.upmove, afterCommand.viewangles.x, afterCommand.viewangles.y,
		afterCommand.viewangles.z);
	return true;
}

void CBotEmpires::observeNormalSpawn()
{
	if (m_normalStart.spawnState == EmpiresNormalSpawnState::IDLE ||
		m_normalStart.spawnState == EmpiresNormalSpawnState::COMPLETE)
	{
		return;
	}

	if (m_pEdict == nullptr || m_pEdict->IsFree() || engine == nullptr ||
		gpGlobals == nullptr || playerinfomanager == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires normal spawn state=%s result=FAILED reason=client identity unavailable",
			normalSpawnStateName(m_normalStart.spawnState));
		m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		return;
	}

	const int index = engine->IndexOfEdict(m_pEdict);
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if ((m_normalStart.spawnExpectedIndex > 0 && index != m_normalStart.spawnExpectedIndex) ||
		(m_normalStart.spawnExpectedUserId > 0 && userId != m_normalStart.spawnExpectedUserId) ||
		(m_normalStart.spawnExpectedEdict != nullptr && m_normalStart.spawnExpectedEdict != m_pEdict))
	{
		logger->Log(LogLevel::ERROR,
			"Empires normal spawn state=%s result=FAILED reason=client identity changed index=%d expected_index=%d userid=%d expected_userid=%d edict=%p expected_edict=%p",
			normalSpawnStateName(m_normalStart.spawnState), index, m_normalStart.spawnExpectedIndex,
			userId, m_normalStart.spawnExpectedUserId, static_cast<void*>(m_pEdict),
			static_cast<const void*>(m_normalStart.spawnExpectedEdict));
		m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		return;
	}

	int lifeState = -1;
	const bool lifeStateKnown = readEmpiresIntProperty(m_pEdict, "m_lifeState", lifeState);
	int desiredSpawn = -1;
	const bool desiredSpawnKnown = readEmpiresIntProperty(m_pEdict, "m_iDesiredSpawn", desiredSpawn);
	float respawnTimer = 0.0f;
	const bool respawnTimerKnown = readEmpiresFloatProperty(m_pEdict,
		"m_flTimeToRespawn", respawnTimer);

	if (lifeStateKnown && (!m_normalStart.spawnLastLifeStateKnown ||
		m_normalStart.spawnLastLifeState != lifeState))
	{
		logger->Log(LogLevel::INFO,
			"Empires normal spawn transition index=%d userid=%d state=%s life_state=%d life_state_name=%s desired_spawn=%d timer=%.3f health=%d",
			index, userId, normalSpawnStateName(m_normalStart.spawnState), lifeState,
			lifeStateName(lifeState), desiredSpawnKnown ? desiredSpawn : -1,
			respawnTimerKnown ? respawnTimer : 0.0f,
			playerinfomanager->GetPlayerInfo(m_pEdict)->GetHealth());
		m_normalStart.spawnLastLifeStateKnown = true;
		m_normalStart.spawnLastLifeState = lifeState;
	}

	if (respawnTimerKnown && (!m_normalStart.spawnLastTimerKnown ||
		std::fabs(m_normalStart.spawnLastTimer - respawnTimer) > 0.0005f))
	{
		logger->Log(LogLevel::INFO,
			"Empires normal spawn timer index=%d userid=%d old=%.3f new=%.3f state=%s",
			index, userId, m_normalStart.spawnLastTimerKnown ? m_normalStart.spawnLastTimer : -1.0f,
			respawnTimer, normalSpawnStateName(m_normalStart.spawnState));
		m_normalStart.spawnLastTimerKnown = true;
		m_normalStart.spawnLastTimer = respawnTimer;
	}

	const int health = playerinfomanager->GetPlayerInfo(m_pEdict)->GetHealth();
	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	const bool classKnown = readEmpiresClass(m_pEdict, classId, classDesired,
		classDesiredKnown, classPropertyName);
	const bool validPlayableClass = classKnown && classId >= EMP_CLASS_SCOUT && classId <= EMP_CLASS_ENGINEER;
	const bool classMatches = classKnown && classId == m_iDesiredClass;
	const bool aliveBase = lifeStateKnown && lifeState == LIFE_ALIVE && health > 0 &&
		!playerinfomanager->GetPlayerInfo(m_pEdict)->IsDead();
	// Never trap a bot that is already alive on the map in WAITING_FOR_RESPAWNABLE (coast
	// 20261128-154057: a rejected mid-match class switch left 4 living bots frozen in barracks).
	if (aliveBase && validPlayableClass && !classMatches)
	{
		RCBOT_DIAG("[RCBOT2] normal-spawn class-mismatch-alive userid=%d actual=%d desired=%d\n",
			userId, classId, m_iDesiredClass);
		m_iDesiredClass = classId; // a requested switch stays pending (m_iEmpiresPendingClass) until death
	}
	const bool alive = aliveBase && (classMatches || validPlayableClass);

	++m_normalStart.spawnFrames;

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::SPAWNPOINT_REQUESTED)
	{
		if (alive)
		{
			logNormalSpawnInventory();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn result=COMPLETE reason=automatic-spawn index=%d userid=%d team=%d class=%d property=%s desired_spawn=%d health=%d life_state=%d",
				index, userId, m_iDesiredTeam, classId,
				classPropertyName != nullptr ? classPropertyName : "unavailable",
				desiredSpawnKnown ? desiredSpawn : -1, health, lifeState);
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			adoptElectedCommanderSeatIfNeeded();
			return;
		}

		if (desiredSpawnKnown && desiredSpawn == m_normalStart.spawn)
		{
			m_normalStart.spawnState = EmpiresNormalSpawnState::WAITING_FOR_RESPAWNABLE;
			m_normalStart.spawnFrames = 0;
			m_normalStart.spawnDeadline = engine->Time() + kNormalSpawnReadinessTimeout;
			logger->Log(LogLevel::INFO,
				"Empires normal spawn transition state=%s index=%d userid=%d selected_spawn=%d desired_spawn=%d life_state=%d life_state_name=%s timer=%.3f",
				normalSpawnStateName(m_normalStart.spawnState), index, userId, m_normalStart.spawn,
				desiredSpawn, lifeState, lifeStateName(lifeState),
				respawnTimerKnown ? respawnTimer : 0.0f);
			return;
		}

		if (engine->Time() >= m_normalStart.spawnDeadline)
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=spawn-selection-not-acknowledged index=%d userid=%d selected_spawn=%d desired_spawn=%d desired_spawn_known=%d frames=%d",
				index, userId, m_normalStart.spawn, desiredSpawnKnown ? desiredSpawn : -1,
				desiredSpawnKnown ? 1 : 0, m_normalStart.spawnFrames);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		}
		return;
	}

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::WAITING_FOR_RESPAWNABLE)
	{
		if (EmpiresIsPreGameCountdown())
		{
			m_normalStart.spawnDeadline = engine->Time() + kNormalSpawnReadinessTimeout;
			submitNormalSpawnUserCmd(0, "pregame-wait-neutral");
			return;
		}
		if (alive)
		{
			logNormalSpawnInventory();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn result=COMPLETE reason=automatic-spawn index=%d userid=%d class=%d desired_spawn=%d health=%d life_state=%d",
				index, userId, classId, desiredSpawnKnown ? desiredSpawn : -1, health, lifeState);
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			adoptElectedCommanderSeatIfNeeded();
			return;
		}

		if (lifeStateKnown && lifeState == LIFE_RESPAWNABLE)
		{
			m_normalStart.spawnState = EmpiresNormalSpawnState::ATTACK_FRAME_1;
			m_normalStart.spawnConfirmEarliestTime = engine->Time() +
				kNormalSpawnConfirmDelaySeconds;
			logger->Log(LogLevel::INFO,
				"Empires normal spawn transition state=%s index=%d userid=%d life_state=%d life_state_name=%s selected_spawn=%d timer=%.3f confirm_delay_until=%.3f",
				normalSpawnStateName(m_normalStart.spawnState), index, userId, lifeState,
				lifeStateName(lifeState), m_normalStart.spawn,
				respawnTimerKnown ? respawnTimer : 0.0f,
				m_normalStart.spawnConfirmEarliestTime);
			return;
		}

		// Empires advances the normal fake client's death/respawn lifecycle
		// when it receives the same neutral UserCmd stream used by the verified
		// controller path. This remains the only input owner while waiting; no
		// movement, combat or navigation input is introduced.
		if (!submitNormalSpawnUserCmd(0, "respawn-wait-neutral"))
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=respawn-wait-neutral-input-failed index=%d",
				index);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			return;
		}

		if (engine->Time() >= m_normalStart.spawnDeadline)
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=respawnable-not-reached index=%d userid=%d selected_spawn=%d desired_spawn=%d health=%d life_state=%d life_state_known=%d timer=%.3f frames=%d",
				index, userId, m_normalStart.spawn, desiredSpawnKnown ? desiredSpawn : -1,
				health, lifeState, lifeStateKnown ? 1 : 0,
				respawnTimerKnown ? respawnTimer : 0.0f, m_normalStart.spawnFrames);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		}
		return;
	}

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::ATTACK_FRAME_1 ||
		m_normalStart.spawnState == EmpiresNormalSpawnState::ATTACK_FRAME_2)
	{
		if (EmpiresIsPreGameCountdown())
		{
			submitNormalSpawnUserCmd(0, "pregame-hold-neutral");
			return;
		}
		if (alive)
		{
			logNormalSpawnInventory();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn result=COMPLETE reason=automatic-spawn-before-confirm index=%d userid=%d class=%d health=%d life_state=%d",
				index, userId, classId, health, lifeState);
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			adoptElectedCommanderSeatIfNeeded();
			return;
		}

		if (!lifeStateKnown || lifeState != LIFE_RESPAWNABLE)
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=respawnable-state-lost-before-confirm index=%d userid=%d life_state=%d life_state_known=%d",
				index, userId, lifeState, lifeStateKnown ? 1 : 0);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			return;
		}

		// Empires consumes the attack edge on a later player-think pass.  The
		// previously verified '<' boundary must remain permissive, but an exact
		// engine-time equality can still submit one frame too early: a repeated
		// recovery run reached LIFE_RESPAWNABLE, accepted both attack frames and
		// then remained there until the observer timed out.  Wait one simulation
		// tick past the deadline so the command is processed on a subsequent
		// player-think pass without changing the public attack protocol.
		const float confirmTick =
			gpGlobals != nullptr && std::isfinite(gpGlobals->interval_per_tick) &&
			gpGlobals->interval_per_tick > 0.0f ? gpGlobals->interval_per_tick : 0.0f;
		if (engine->Time() < m_normalStart.spawnConfirmEarliestTime + confirmTick)
		{
			if (!submitNormalSpawnUserCmd(0, "respawn-ready-neutral"))
			{
				logger->Log(LogLevel::ERROR,
					"Empires normal spawn result=FAILED reason=respawn-ready-delay-input-failed index=%d userid=%d",
					index, userId);
				m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			}
			return;
		}

		const bool firstAttackFrame =
			m_normalStart.spawnState == EmpiresNormalSpawnState::ATTACK_FRAME_1;
		const char* phase = firstAttackFrame ? "attack-frame-1" : "attack-frame-2";
		if (firstAttackFrame && !m_normalStart.spawnEligibilityLogged)
		{
			const edict_t* pSpawn = m_normalStart.spawnSelectionEdict;
			edict_t* pSpawnMutable = const_cast<edict_t*>(pSpawn);
			const int spawnIndex = pSpawn != nullptr && engine != nullptr ?
				engine->IndexOfEdict(pSpawnMutable) : -1;
			const char* spawnClass = pSpawn != nullptr && !pSpawn->IsFree() &&
				pSpawn->GetClassName() != nullptr ? pSpawn->GetClassName() : "unavailable";
			IServerUnknown* pSpawnUnknown = pSpawnMutable != nullptr && !pSpawnMutable->IsFree() ?
				pSpawnMutable->GetUnknown() : nullptr;
			CBaseEntity* pSpawnEntity = pSpawnUnknown != nullptr ?
				pSpawnUnknown->GetBaseEntity() : nullptr;
			char pointNumber[32] = {};
			char startDisabled[32] = {};
			char spawnFlags[32] = {};
			const bool pointNumberKnown = pSpawnEntity != nullptr && servertools != nullptr &&
				servertools->GetKeyValue(pSpawnEntity, "pointNumber", pointNumber, sizeof(pointNumber));
			const bool startDisabledKnown = pSpawnEntity != nullptr && servertools != nullptr &&
				servertools->GetKeyValue(pSpawnEntity, "StartDisabled", startDisabled, sizeof(startDisabled));
			const bool spawnFlagsKnown = pSpawnEntity != nullptr && servertools != nullptr &&
				servertools->GetKeyValue(pSpawnEntity, "spawnflags", spawnFlags, sizeof(spawnFlags));
			bool disabled = false;
			const bool disabledKnown = pSpawn != nullptr &&
				readEmpiresEntityBoolProperty(pSpawn, "m_bDisabled", disabled);
			int playerFlags = -1;
			const bool playerFlagsKnown = readEmpiresIntProperty(m_pEdict, "m_fFlags", playerFlags);
			const Vector spawnOrigin = pSpawn != nullptr && !pSpawn->IsFree() ?
				CBotGlobals::entityOrigin(const_cast<edict_t*>(pSpawn)) : Vector(0.0f, 0.0f, 0.0f);
			const bool spawnOriginKnown = spawnOrigin.IsValid();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn eligibility index=%d userid=%d team=%d class=%d curtime=%.3f engine_time=%.3f player_life=%d health=%d desired_spawn=%d respawn_timer=%.3f spawn_index=%d spawn_class=%s pointNumber=%s pointNumber_known=%d spawn_origin=(%.1f %.1f %.1f) spawn_origin_known=%d StartDisabled=%s StartDisabled_known=%d spawnflags=%s spawnflags_known=%d m_bDisabled=%d m_bDisabled_known=%d player_flags=0x%x player_flags_known=%d round_team_eligibility=unknown",
				index, userId, m_iDesiredTeam, classId,
				gpGlobals != nullptr ? gpGlobals->curtime : 0.0f,
				engine != nullptr ? engine->Time() : 0.0f, lifeState, health,
				desiredSpawnKnown ? desiredSpawn : -1,
				respawnTimerKnown ? respawnTimer : 0.0f, spawnIndex, spawnClass,
				pointNumberKnown ? pointNumber : "unavailable", pointNumberKnown ? 1 : 0,
				spawnOrigin.x, spawnOrigin.y, spawnOrigin.z, spawnOriginKnown ? 1 : 0,
				startDisabledKnown ? startDisabled : "unavailable", startDisabledKnown ? 1 : 0,
				spawnFlagsKnown ? spawnFlags : "unavailable", spawnFlagsKnown ? 1 : 0,
				disabled ? 1 : 0, disabledKnown ? 1 : 0, playerFlags,
				playerFlagsKnown ? 1 : 0);
			m_normalStart.spawnEligibilityLogged = true;
		}
		if (!submitNormalSpawnUserCmd(IN_ATTACK, phase))
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=spawn-confirm-input-failed phase=%s",
				phase);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			return;
		}

		// Empires' PlayerDeathThink consumes the current m_nButtons state on a
		// later player-think pass. Keep the attack held for the same two-frame
		// sequence already proven by the controller probe, then send the neutral
		// release so the edge is cleanly closed.
		m_normalStart.spawnState = firstAttackFrame ?
			EmpiresNormalSpawnState::ATTACK_FRAME_2 :
			EmpiresNormalSpawnState::RELEASE_FRAME;
		logger->Log(LogLevel::INFO,
			"Empires normal spawn transition state=%s index=%d userid=%d attack_frame=%s",
			normalSpawnStateName(m_normalStart.spawnState), index, userId,
			firstAttackFrame ? "first" : "second");
		return;
	}

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::RELEASE_FRAME)
	{
		if (!submitNormalSpawnUserCmd(0, "release"))
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=spawn-confirm-release-failed index=%d userid=%d",
				index, userId);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			return;
		}

		m_normalStart.spawnState = EmpiresNormalSpawnState::OBSERVING_RESULT;
		m_normalStart.spawnFrames = 0;
		m_normalStart.spawnObserveDeadline = engine->Time() + kNormalSpawnResultTimeout;
		logger->Log(LogLevel::INFO,
			"Empires normal spawn transition state=%s index=%d userid=%d",
			normalSpawnStateName(m_normalStart.spawnState), index, userId);
		return;
	}

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::OBSERVING_RESULT)
	{
		if (alive)
		{
			logNormalSpawnInventory();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn result=COMPLETE index=%d userid=%d team=%d class=%d property=%s desired_spawn=%d health=%d life_state=%d life_state_name=%s frames=%d",
				index, userId, m_iDesiredTeam, classId,
				classPropertyName != nullptr ? classPropertyName : "unavailable",
				desiredSpawnKnown ? desiredSpawn : -1, health, lifeState,
				lifeStateName(lifeState), m_normalStart.spawnFrames);
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			return;
		}

		if (engine->Time() >= m_normalStart.spawnObserveDeadline)
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=client-remained-not-alive index=%d userid=%d team=%d class=%d class_matches=%d desired_spawn=%d health=%d life_state=%d life_state_known=%d frames=%d",
				index, userId, m_iDesiredTeam, classId, classMatches ? 1 : 0,
				desiredSpawnKnown ? desiredSpawn : -1, health, lifeState,
				lifeStateKnown ? 1 : 0, m_normalStart.spawnFrames);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		}
	}
}

void CBotEmpires::logNormalSpawnInventory() const
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || logger == nullptr ||
		engine == nullptr)
	{
		return;
	}

	const edict_t* activeWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
	const char* activeName = activeWeapon != nullptr && !activeWeapon->IsFree() &&
		activeWeapon->GetClassName() != nullptr ? activeWeapon->GetClassName() :
		"unavailable";

	char ownedWeapons[1024] = {};
	const CBaseHandle* weaponHandles = CClassInterface::getWeaponList(m_pEdict);
	if (weaponHandles != nullptr)
	{
		for (int slot = 0; slot < MAX_WEAPONS; ++slot)
		{
			const int entryIndex = weaponHandles[slot].GetEntryIndex();
			if (entryIndex <= 0)
			{
				continue;
			}

			edict_t* weapon = INDEXENT(entryIndex);
			if (weapon == nullptr || weapon->IsFree() ||
				CClassInterface::getWeaponState(weapon) == WEAPON_NOT_CARRIED ||
				weapon->GetClassName() == nullptr)
			{
				continue;
			}

			if (ownedWeapons[0] != '\0')
			{
				std::strncat(ownedWeapons, ",", sizeof(ownedWeapons) -
					std::strlen(ownedWeapons) - 1);
			}
			std::strncat(ownedWeapons, weapon->GetClassName(),
				sizeof(ownedWeapons) - std::strlen(ownedWeapons) - 1);
		}
	}

	logger->Log(LogLevel::INFO,
		"Empires normal spawn inventory index=%d userid=%d active_weapon=%s owned_weapons=%s source=public_weapon_list",
		engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
		activeName, ownedWeapons[0] != '\0' ? ownedWeapons : "unavailable");
}

void CBotEmpires::resetNormalStartState()
{
	m_normalStart.teamStartComplete = false;
	m_normalStart.teamCommandPending = false;
	m_normalStart.teamStartFailed = false;
	m_normalStart.team = -1;
	m_normalStart.teamFrames = 0;
	m_normalStart.teamDeadline = 0.0f;
	m_normalStart.teamEdict = nullptr;
	m_normalStart.classStartComplete = false;
	m_normalStart.classCommandPending = false;
	m_normalStart.classStartFailed = false;
	m_normalStart.cls = -1;
	m_normalStart.classFrames = 0;
	m_normalStart.classDeadline = 0.0f;
}

// Stand up after a revive (see suppressBotThink). Height = the player's collision box height:
// standing about 72, ducked 36; lying is what the log shows (height0).
void CBotEmpires::tickEmpiresReviveGetUp()
{
	if (m_revive.getUpSince < 0.0f || engine == nullptr || m_pEdict == nullptr)
		return;
	if (!CBotGlobals::entityIsAlive(m_pEdict))
	{
		m_revive.getUpSince = -1.0f;
		return;
	}
	const float now = engine->Time();
	const float t = now - m_revive.getUpSince;
	ICollideable* box = m_pEdict->GetCollideable();
	const float height = box != nullptr ? box->OBBMaxs().z - box->OBBMins().z : -1.0f;
	// dev_revive 26.11.: the box is still 72 at the revive and drops to 16 (lying) right after it.
	if (m_revive.getUpHeight0 < 0.0f || height < m_revive.getUpHeight0)
		m_revive.getUpHeight0 = height; // lowest height seen
	const bool seenLying = m_revive.getUpHeight0 < 30.0f;
	if (m_revive.getUpStoodAt < 0.0f && seenLying && height >= 60.0f)
		m_revive.getUpStoodAt = t;
	const int mode = rcbot_empires_revive_getup.GetInt(); // 1 jump, 2 duck, 3 both (alternating)
	if (m_revive.getUpStoodAt < 0.0f && height < 60.0f && t >= 0.3f && now >= m_revive.getUpNextPress &&
		m_pButtons != nullptr)
	{
		const bool useDuck = mode == 2 || (mode == 3 && (m_revive.getUpPresses % 2) == 1);
		m_pButtons->tap(useDuck ? IN_DUCK : IN_JUMP);
		++m_revive.getUpPresses;
		m_revive.getUpNextPress = now + 0.5f;
	}
	if (t >= 6.0f || (m_revive.getUpStoodAt >= 0.0f && t >= m_revive.getUpStoodAt + 0.5f))
	{
		RCBOT_DIAG("[RCBOT2] revive getup userid=%d mode=%d min_height=%.0f height=%.0f stood_at=%.1f presses=%d\n",
			engine->GetPlayerUserId(m_pEdict), mode, m_revive.getUpHeight0, height, m_revive.getUpStoodAt,
			m_revive.getUpPresses);
		m_revive.getUpSince = -1.0f;
	}
}


bool CBotEmpires::suppressBotThink()
{
	// Observe before any Empires-specific think gate. Normal spawn and respawn
	// confirmation runs behind this gate, so observing only from modThink()
	// misses the dead state and cannot report the later alive transition.
	// Runtime Local Yielding ticks separately via EmpiresLocalYielding::Tick().
	EmpiresAnalysis::ObserveBot(this);
	tickEmpiresDeadSquadLeadership();

	// A kicked fake client can be replaced at the same edict address. Reset the
	// normal Empires state before the terminal path gate, using the engine user
	// id as the client-generation identity.
	if (m_pEdict != nullptr && engine != nullptr)
	{
		const int currentUserId = engine->GetPlayerUserId(m_pEdict);
		if (currentUserId > 0 && currentUserId != m_normalStart.lifecycleUserId)
		{
			if (m_normalStart.lifecycleUserId > 0)
				RCBotLocalYielding::ClearBot(m_normalStart.lifecycleUserId);
			m_normalStart.lifecycleUserId = currentUserId;
			m_normalStart.teamEdict = nullptr;
			// The full normal-state reset is performed by startGame() once the
			// null team-edict marker is observed.
			m_normalStart.startGameEntryLogged = false;
			m_normalStart.thinkObserverEntryLogged = false;
			logger->Log(LogLevel::INFO,
				"Empires normal lifecycle=new-client-generation userid=%d state-reset=1",
				currentUserId);
		}
	}

	if (CBotGlobals::entityIsAlive(m_pEdict) && !m_normalStart.deathEventPending)
		m_classSwitch.respawn = false;
	// A revive Engineer is on the way: stay dead (as a player waits in the spawn menu).
	// Revived during the hold: alive again, so no respawn (selection would move the bot).
	if (m_normalStart.deathEventPending && m_revive.holdActive && CBotGlobals::entityIsAlive(m_pEdict))
	{
		m_normalStart.deathEventPending = false;
		m_revive.holdActive = false;
		RCBOT_DIAG("[RCBOT2] revive revived-skip-respawn userid=%d\n", engine->GetPlayerUserId(m_pEdict));
		// Human test 26.11.: a player is revived lying and has to get up (duck or jump); the bot stayed
		// down and crawled on. Press the get-up keys for a few seconds and log whether it stood up.
		m_revive.getUpSince = rcbot_empires_revive_getup.GetInt() > 0 ? engine->Time() : -1.0f;
		m_revive.getUpNextPress = 0.0f;
		m_revive.getUpStoodAt = -1.0f;
		m_revive.getUpPresses = 0;
		m_revive.getUpHeight0 = -1.0f;
		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_DUCK);
	}
	tickEmpiresReviveGetUp();
	if (m_normalStart.deathEventPending && holdRespawnForRevive())
	{
		m_revive.holdActive = true;
		return true;
	}
	m_revive.holdActive = false;
	tickEmpiresDeadSpawnValidation();
	if (beginNormalRespawn())
		return false;

	// During normal Empires spawn selection/confirmation, suppress the generic
	// bot loop as well. observeNormalSpawn() owns the bounded input sequence and
	// keeps navigation, combat and movement out of these frames.
	if (m_normalStart.spawnState != EmpiresNormalSpawnState::IDLE &&
		m_normalStart.spawnState != EmpiresNormalSpawnState::COMPLETE &&
		m_normalStart.spawnState != EmpiresNormalSpawnState::FAILED)
	{
		if (!m_normalStart.thinkObserverEntryLogged)
		{
			logger->Log(LogLevel::INFO,
				"Empires normal think observer entry index=%d userid=%d edict=%p state=%s",
				engine != nullptr && m_pEdict != nullptr ? engine->IndexOfEdict(m_pEdict) : -1,
				engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
				static_cast<void*>(m_pEdict), normalSpawnStateName(m_normalStart.spawnState));
			m_normalStart.thinkObserverEntryLogged = true;
		}
		observeNormalSpawn();
		// Do not submit UserCmds while the normal Empires client is waiting for
		// LIFE_RESPAWNABLE. The successful controller path remains input-free in
		// this interval; only the bounded attack/release confirmation below owns
		// UserCmd submission after readiness is observed.
		return true;
	}

	return false;
}

// Portable DT_SDKPlayer::m_flTimeToRespawn (+0x1428 fallback): respawn time gate of CEmpGameRules::FPlayerCanRespawn.
void SetEmpiresRespawnGate(edict_t* e, float until)
{
	if (float* ptr = static_cast<float*>(EmpiresFindEntityPropPtr(e, "m_flTimeToRespawn", 0x1428u)))
		*ptr = until;
}

bool CBotEmpires::startGame()
{
	if (m_pEdict == nullptr || m_pPlayerInfo == nullptr ||
		helpers == nullptr || engine == nullptr)
	{
		return false;
	}

	if (!m_normalStart.startGameEntryLogged)
	{
		logger->Log(LogLevel::INFO,
			"Empires normal startGame entry index=%d userid=%d edict=%p state=%s team_edict=%p team_complete=%d team_pending=%d class_complete=%d class_pending=%d controller=%s playerinfo=%s",
			engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
			static_cast<void*>(m_pEdict), normalSpawnStateName(m_normalStart.spawnState),
			static_cast<const void*>(m_normalStart.teamEdict), m_normalStart.teamStartComplete ? 1 : 0,
			m_normalStart.teamCommandPending ? 1 : 0, m_normalStart.classStartComplete ? 1 : 0,
			m_normalStart.classCommandPending ? 1 : 0, m_pController != nullptr ? "available" : "null",
			m_pPlayerInfo != nullptr ? "available" : "null");
		m_normalStart.startGameEntryLogged = true;
	}

	// A CBotEmpires slot can be reused after a fake client disconnects. Do not
	// carry the previous client's team-start state into the new edict.
	if (m_normalStart.teamEdict != m_pEdict)
	{
		m_normalStart.teamEdict = m_pEdict;
		m_normalStart.teamStartComplete = false;
		m_normalStart.teamCommandPending = false;
		m_normalStart.teamStartFailed = false;
		m_normalStart.team = -1;
		m_normalStart.teamFrames = 0;
		m_normalStart.teamDeadline = 0.0f;
		m_normalStart.classStartComplete = false;
		m_normalStart.classCommandPending = false;
		m_normalStart.classStartFailed = false;
		m_normalStart.loadoutRequested = false;
		m_normalStart.loadoutAccepted = false;
		m_normalStart.cls = -1;
		m_normalStart.classFrames = 0;
		m_normalStart.classDeadline = 0.0f;
		m_normalStart.spawnState = EmpiresNormalSpawnState::IDLE;
		m_normalStart.spawn = -1;
		m_normalStart.spawnFrames = 0;
		m_normalStart.spawnDeadline = 0.0f;
		m_normalStart.spawnObserveDeadline = 0.0f;
		m_normalStart.spawnConfirmEarliestTime = 0.0f;
		m_normalStart.spawnExpectedIndex = -1;
		m_normalStart.spawnExpectedUserId = -1;
		m_normalStart.spawnExpectedEdict = nullptr;
		m_normalStart.spawnSelectionEdict = nullptr;
		m_normalStart.spawnEligibilityLogged = false;
		m_normalStart.spawnLastLifeStateKnown = false;
		m_normalStart.spawnLastLifeState = -1;
		m_normalStart.spawnLastTimerKnown = false;
		m_normalStart.spawnLastTimer = 0.0f;
		m_normalStart.deathEventPending = false;
		m_footCombat.approachTarget = nullptr;
		m_footCombat.approachTaskIssued = false;
		m_footCombat.lastEnemyObscured = false;
		m_footCombat.lastEnemySearchActive = false;
		m_footCombat.lastEnemySearchTaskLogged = false;
		m_squad.observed = -1;
		m_squad.positionObserved = -1;
		m_squad.leaderObserved = false;
		m_squad.leaderKnownObserved = false;
		m_squad.nextActionTime = 0.0f;
		m_squad.joinAttempts = 0;
		resetEmpiresSquadGoalState();
		m_footCombat.engaged = false;
		m_engSupport.taskIssued = false;
		m_engSupport.nearby = false;
		m_engSupport.buildingIndex = -1;
		m_engSupport.waypoint = -1;
		m_engSupport.rejectedBuildingIndex = -1;
		m_engSupport.rejectedWaypoint = -1;
		m_engSupport.waypointOrigin = vec3_origin;
		m_engSupport.nextTime = 0.0f;
		m_engSupport.rejectedUntil = 0.0f;
		m_mortar.state = EmpiresMortarActionState::IDLE;
		m_mortar.team = -1;
		m_mortar.expectedIndex = -1;
		m_mortar.expectedUserId = -1;
		m_mortar.expectedEdict = nullptr;
		m_mortar.weapon = nullptr;
		m_mortar.shellBaseline = 0;
		m_mortar.shellIndex = -1;
		m_mortar.ammoBefore = -1;
		m_mortar.ammoAfter = -1;
		m_mortar.frames = 0;
		m_mortar.postureLogged = false;
		m_mortar.attackLogged = false;
		m_mortar.releaseLogged = false;
		m_mortar.deadline = 0.0f;
		m_mortar.shellDeadline = 0.0f;
		m_engRepairAction.state = EmpiresEngineerRepairActionState::IDLE;
		m_engRepairAction.team = -1;
		m_engRepairAction.expectedIndex = -1;
		m_engRepairAction.expectedUserId = -1;
		m_engRepairAction.expectedEdict = nullptr;
		m_engRepairAction.building = nullptr;
		m_engRepairAction.buildingIndex = -1;
		m_engRepairAction.healthBefore = -1;
		m_engRepairAction.healthLast = -1;
		m_engRepairAction.maxHealth = -1;
		m_engRepairAction.frames = 0;
		m_engRepairAction.deadline = 0.0f;
		m_engRepairAction.requireFullHealth = false;
		m_engRepairAction.progressLogged = false;
		m_engRepairAction.resetContactTracking(0.0f);
		m_mortar.aimRequested = false;
		m_mortar.aimTargetWaypoint = -1;
		m_mortar.aimTarget = Vector(0.0f, 0.0f, 0.0f);
		m_mortar.aimAngles = QAngle(0.0f, 0.0f, 0.0f);
		m_mortar.aimLaunchOrigin = Vector(0.0f, 0.0f, 0.0f);
		m_mortar.aimComputed = false;
		m_mortar.aimViewApplied = false;
		m_mortar.aimTrajectorySamples = 0;
		m_mortar.aimLastSampleTime = 0.0f;
		m_mortar.aimFirstShellOrigin = Vector(0.0f, 0.0f, 0.0f);
		m_mortar.aimLastShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	}

	const int currentTeam = m_pPlayerInfo->GetTeamIndex();
	if (currentTeam != EMP_TEAM_NF && currentTeam != EMP_TEAM_BE)
	{
		if (m_normalStart.teamStartFailed)
			return false;

		if (m_normalStart.teamCommandPending)
		{
			++m_normalStart.teamFrames;
			if (currentTeam == m_normalStart.team)
			{
				m_normalStart.teamStartComplete = true;
				m_normalStart.teamCommandPending = false;
				logger->Log(LogLevel::INFO,
					"Empires normal bot lifecycle=team-confirmed index=%d team=%d frames=%d",
					engine->IndexOfEdict(m_pEdict), currentTeam, m_normalStart.teamFrames);
			}
			else if (engine->Time() >= m_normalStart.teamDeadline)
			{
				m_normalStart.teamCommandPending = false;
				m_normalStart.teamStartFailed = true;
				logger->Log(LogLevel::ERROR,
					"Empires normal bot lifecycle=team-failed index=%d requested_team=%d team_after=%d frames=%d",
					engine->IndexOfEdict(m_pEdict), m_normalStart.team, currentTeam,
					m_normalStart.teamFrames);
			}
			return false;
		}

		int requestedTeam = m_iDesiredTeam;
		if (requestedTeam != EMP_TEAM_NF && requestedTeam != EMP_TEAM_BE)
		{
			requestedTeam = CBotGlobals::numPlayersOnTeam(EMP_TEAM_BE, false) <=
				CBotGlobals::numPlayersOnTeam(EMP_TEAM_NF, false) ?
				EMP_TEAM_BE : EMP_TEAM_NF;
		}

		char command[32];
		snprintf(command, sizeof(command), "jointeam %d\n", requestedTeam);
		logger->Log(LogLevel::INFO,
			"Empires normal bot lifecycle=team-requested index=%d requested_team=%d team_before=%d command=%s",
			engine->IndexOfEdict(m_pEdict), requestedTeam, currentTeam, command);

		// A fake client spawns alive in Unassigned (CEmpPlayer::Spawn puts team 0 at an
		// emp_info_map_overview), and CBasePlayer::ChangeTeam 0x7eea75 kills every player whose
		// m_lifeState is not LIFE_DEAD ("committed suicide" on join, plus emp_sv_respawn_penalty).
		// Humans are made dead observers in FinishClientPutInServer 0x624900, which skips bots:
		// mark the bot dead the same way before joining (RE spawn.md, expert 2026-11-15).
		if (currentTeam == 0)
		{
			CClassInterfaceValue lifeProp("CEmpPlayer", "m_lifeState", 0);
			lifeProp.findOffset();
			byte* life = lifeProp.getBytePointer(m_pEdict);
			if (life != nullptr && *life == 0)
			{
				*life = 2; // LIFE_DEAD
				// pl.deadflag: SendProp offset, else CBasePlayer +0xa38 (FinishClientPutInServer) on
				// the known binary.
				unsigned deadOffset = 0;
				ServerClass* cls = m_pEdict->GetNetworkable() != nullptr ? m_pEdict->GetNetworkable()->GetServerClass() : nullptr;
				if (cls == nullptr || !UTIL_FindSendPropInfo(cls, "deadflag", &deadOffset) || deadOffset == 0)
					deadOffset = EmpiresBinaryOffsetsTrusted() ? 0xa38u : 0u;
				CBaseEntity* base = m_pEdict->GetUnknown() != nullptr ? m_pEdict->GetUnknown()->GetBaseEntity() : nullptr;
				if (deadOffset != 0 && base != nullptr)
					*(reinterpret_cast<char*>(base) + deadOffset) = 1;
				m_pEdict->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED;
				logger->Log(LogLevel::INFO,
					"Empires normal bot lifecycle=join-dead index=%d deadflag_offset=0x%x",
					engine->IndexOfEdict(m_pEdict), deadOffset);
			}
		}

		// EngiBots (paid for by a commander) and bots with an explicit team request bypass
		// CEmpPlayer::JoinTeam's CEmpTeam::CanJoin team-balance check (which otherwise flips
		// the bot to the opposite team when one side has more players) via IPlayerInfo::ChangeTeam,
		// calling CEmpPlayer::ChangeTeam directly on both Linux and Windows.
		const bool forceExplicitTeam = EmpiresIsEngibot(m_pEdict) ||
			(m_iDesiredTeam == EMP_TEAM_NF || m_iDesiredTeam == EMP_TEAM_BE);
		IPlayerInfo* joinInfo = (forceExplicitTeam && playerinfomanager != nullptr) ?
			playerinfomanager->GetPlayerInfo(m_pEdict) : nullptr;
		if (joinInfo != nullptr)
		{
			joinInfo->ChangeTeam(requestedTeam);
		}
		else
		{
			// Public Empires command route for auto-balanced bots. Only team selection is
			// performed here; class, loadout and spawn are separate stages.
			helpers->ClientCommand(m_pEdict, command);
		}
		// The dead bot on its new team is respawnable at once: PlayerDeathThink runs
		// CEmpGameRules::FPlayerCanRespawn 0x39a4f0, which takes a ticket (tickets_balance -1.0,
		// 0x39aba6) although the class/spawn stages have not run and the spawn fails, then the real
		// spawn takes a second one (trace 20261126-1323: 200->199 at team-confirmed, ->198 at spawn).
		// Hold its respawn gate (+0x1428, checked at 0x39a576 before any ticket code) until
		// emp_spawn_select releases it.
		SetEmpiresRespawnGate(m_pEdict, (gpGlobals != nullptr ? gpGlobals->curtime : engine->Time()) + 5.0f);
		m_normalStart.teamCommandPending = true;
		m_normalStart.team = requestedTeam;
		m_normalStart.teamFrames = 0;
		m_normalStart.teamDeadline = engine->Time() + 3.0f;
		return false;
	}

	if (!m_normalStart.teamStartComplete)
	{
		logger->Log(LogLevel::INFO,
			"Empires normal bot lifecycle=team-confirmed index=%d team=%d",
			engine->IndexOfEdict(m_pEdict), currentTeam);
	}
	m_normalStart.teamStartComplete = true;
	m_normalStart.teamCommandPending = false;
	if (m_normalStart.spawnState == EmpiresNormalSpawnState::FAILED)
	{
		// The 4 s result window can expire before the next respawn wave; Empires spawns the bot
		// later anyway (rainbowroad: 11 of 22 bots idle for up to 490 s). A bot that is alive
		// with its requested class has simply spawned late: continue as after COMPLETE.
		IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(m_pEdict) : nullptr;
		int classId = -1;
		bool classDesired = false;
		bool classDesiredKnown = false;
		const char* classPropertyName = nullptr;
		const bool classKnown = readEmpiresClass(m_pEdict, classId, classDesired,
			classDesiredKnown, classPropertyName);
		const bool validPlayableClass = classKnown && classId >= EMP_CLASS_SCOUT && classId <= EMP_CLASS_ENGINEER;
		if (info != nullptr && !info->IsDead() && info->GetHealth() > 0 &&
			(classKnown && (classId == m_iDesiredClass || validPlayableClass)))
		{
			if (classId != m_iDesiredClass)
			{
				RCBOT_DIAG("[RCBOT2] normal-spawn class-mismatch-alive userid=%d actual=%d desired=%d\n",
					engine->GetPlayerUserId(m_pEdict), classId, m_iDesiredClass);
				m_iDesiredClass = classId;
			}
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			m_normalStart.spawnExcludeId = -1;
			m_normalStart.spawnRetryCount = 0;
			m_normalStart.spawnRetryAfter = 0.0f;
			logger->Log(LogLevel::INFO,
				"Empires normal spawn recovered-alive index=%d userid=%d class=%d health=%d",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict), classId, info->GetHealth());
		}
		else
		{
			// Clean fallback (5.24): if the selected spawn (e.g. APC or forward barracks) was
			// rejected or destroyed before respawn, exclude it and retry the next available spawn.
			const float now = engine->Time();
			if (now < m_normalStart.spawnRetryAfter)
				return false;
			if (m_normalStart.spawnRetryCount < 3)
			{
				m_normalStart.spawnExcludeId = m_normalStart.spawn;
				++m_normalStart.spawnRetryCount;
			}
			else
			{
				m_normalStart.spawnExcludeId = -1;
				m_normalStart.spawnRetryCount = 0;
				m_normalStart.spawnRetryAfter = now + 5.0f;
				return false;
			}
			m_normalStart.spawnState = EmpiresNormalSpawnState::IDLE;
			m_normalStart.spawn = -1;
			m_normalStart.spawnFrames = 0;
		}
	}
	if (m_normalStart.spawnState == EmpiresNormalSpawnState::COMPLETE)
	{
		// Spawn completion returns directly to the ordinary Empires task loop.
		return CBot::startGame();
	}

	// Default/quota bots created without an explicit class (/botmenu, min_bots/max_bots, or
	// "rcbotd addbot" with no class arg) pick an initial class applying engineer_quota and
	// balanced class ratios right from spawn 0 (TODO 42: fixes parity bug in `(index+team)&3`).
	{
		EmpiresTeamDirector::InitialClassInput initIn;
		EmpiresTeamDirector::ParseAllowedClassesMask(rcbot_empires_allowed_classes.GetString(), initIn.allowed);
		if (m_iDesiredClass < EMP_CLASS_SCOUT || m_iDesiredClass > EMP_CLASS_ENGINEER ||
			!initIn.allowed[m_iDesiredClass])
		{
			initIn.engineerQuotaSetting = rcbot_empires_engineer_quota.GetInt();
			initIn.engineerMaxSharePct = rcbot_empires_engineer_max_share.GetInt();
			bool teamHasCommander = false;
			if (gpGlobals != nullptr && playerinfomanager != nullptr)
			{
				for (int i = 1; i <= gpGlobals->maxClients; ++i)
				{
					edict_t* e = engine->PEntityOfEntIndex(i);
					if (e == nullptr || e->IsFree() || e == m_pEdict || EmpiresIsEngibot(e))
						continue;
					IPlayerInfo* info = playerinfomanager->GetPlayerInfo(e);
					if (info == nullptr || !info->IsConnected() || info->IsHLTV())
						continue;
					CBot* otherBot = info->IsFakeClient() ? CBots::getBotPointer(e) : nullptr;
					CBotEmpires* otherEmp = otherBot != nullptr ? static_cast<CBotEmpires*>(otherBot) : nullptr;
					int pTeam = info->GetTeamIndex();
					if (pTeam != EMP_TEAM_NF && pTeam != EMP_TEAM_BE && otherEmp != nullptr)
						pTeam = otherEmp->m_iDesiredTeam;
					if (pTeam != currentTeam)
						continue;
					++initIn.totalPlayers;
					bool isCmd = false;
					if (CEmpiresMod::readCommanderFlag(e, isCmd) && isCmd)
					{
						teamHasCommander = true;
						continue;
					}
					int cls = -1;
					bool desired = false, desiredKnown = false;
					const char* prop = nullptr;
					readEmpiresClass(e, cls, desired, desiredKnown, prop);
					if (otherEmp != nullptr)
					{
						if (otherEmp->empiresPlannedClass() >= EMP_CLASS_SCOUT &&
							otherEmp->empiresPlannedClass() <= EMP_CLASS_ENGINEER)
							cls = otherEmp->empiresPlannedClass();
						else if (cls < EMP_CLASS_SCOUT || cls > EMP_CLASS_ENGINEER)
							cls = otherEmp->getDesiredClass();
					}
					if (cls >= EMP_CLASS_SCOUT && cls <= EMP_CLASS_ENGINEER)
						++initIn.counts[cls];
				}
			}
			initIn.needAutoCommander = rcbot_empires_auto_commander.GetBool() && !teamHasCommander;
			m_iDesiredClass = EmpiresTeamDirector::ChooseInitialAutoClass(initIn);
			RCBOT_DIAG("[RCBOT2] initial-auto-class userid=%d team=%d class=%d players=%d eng=%d need_cmd=%d\n",
				engine->GetPlayerUserId(m_pEdict), currentTeam, m_iDesiredClass,
				initIn.totalPlayers, initIn.counts[EMP_CLASS_ENGINEER], initIn.needAutoCommander ? 1 : 0);
		}
	}
	if (m_normalStart.classStartComplete)
	{
		// The class stage is complete, but the normal bot must still follow the
		// public Empires spawn-selection and respawn-confirmation path.
		if (!m_normalStart.loadoutAccepted)
		{
			// Match the final two public client commands issued by the normal
			// loadout/spawn UI. This is particularly important on the tutorial
			// map: its tutorial spawn controller does not advance from the
			// loadout screen on emp_spawn_select alone.
			helpers->ClientCommand(m_pEdict, "acceptLoadout\n");
			helpers->ClientCommand(m_pEdict, "emp_map_spawn\n");
			m_normalStart.loadoutAccepted = true;
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=loadout-accepted index=%d team=%d command_order=acceptLoadout,emp_map_spawn public-client-command=1",
				engine->IndexOfEdict(m_pEdict), currentTeam);
			return false;
		}
		if (m_normalStart.spawnState == EmpiresNormalSpawnState::IDLE)
		{
			// Do not spawn before the round/commander countdown ends: keep respawn gate held
			// while in pre-game/vote phase (bots have already joined teams so ThinkPregame advances).
			if (EmpiresIsPreGameCountdown())
			{
				SetEmpiresRespawnGate(m_pEdict, (gpGlobals != nullptr ? gpGlobals->curtime : engine->Time()) + 1.0f);
				return false;
			}
			int spawnId = -1;
			edict_t* spawnEdict = nullptr;
			if (!resolveEmpiresLiveSpawnId(currentTeam, spawnId, spawnEdict))
			{
				logger->Log(LogLevel::ERROR,
					"Empires normal spawn result=FAILED reason=no-public-spawnpoint team=%d index=%d",
					currentTeam, engine->IndexOfEdict(m_pEdict));
				m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
				return false;
			}

			char command[64];
			snprintf(command, sizeof(command), "emp_spawn_select %d\n", spawnId);
			SetEmpiresRespawnGate(m_pEdict, 0.0f); // release the hold set at jointeam
			logger->Log(LogLevel::INFO,
				"Empires normal spawn request index=%d userid=%d team=%d class=%d spawn_id=%d spawn_edict=%p command=%s",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
				currentTeam, m_iDesiredClass, spawnId, static_cast<void*>(spawnEdict), command);
			helpers->ClientCommand(m_pEdict, command);

			m_normalStart.spawnState = EmpiresNormalSpawnState::SPAWNPOINT_REQUESTED;
			m_normalStart.spawn = spawnId;
			m_normalStart.spawnSelectionEdict = spawnEdict;
			m_normalStart.spawnEligibilityLogged = false;
			m_normalStart.spawnFrames = 0;
			m_normalStart.spawnDeadline = engine->Time() + kNormalSpawnSelectionTimeout;
			m_normalStart.spawnExpectedIndex = engine->IndexOfEdict(m_pEdict);
			m_normalStart.spawnExpectedUserId = engine->GetPlayerUserId(m_pEdict);
			m_normalStart.spawnExpectedEdict = m_pEdict;
			m_normalStart.spawnLastLifeStateKnown = false;
			m_normalStart.spawnLastLifeState = -1;
			m_normalStart.spawnLastTimerKnown = false;
			m_normalStart.spawnLastTimer = 0.0f;
			return false;
		}

		return false;
	}

	int currentClass = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	const bool classReadable = readEmpiresClass(m_pEdict, currentClass, classDesired,
		classDesiredKnown, classPropertyName);
	if (!classReadable)
	{
		if (m_normalStart.classCommandPending && engine->Time() >= m_normalStart.classDeadline)
		{
			m_normalStart.classCommandPending = false;
			m_normalStart.classStartFailed = true;
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=class-failed index=%d requested_class=%d reason=dynamic-class-readback-unavailable",
				engine->IndexOfEdict(m_pEdict), m_normalStart.cls);
		}
		return false;
	}

	const int requestedClass = m_iDesiredClass;
	if (m_normalStart.classStartFailed)
		return false;

	if (m_normalStart.classCommandPending)
	{
		++m_normalStart.classFrames;
		// Empires exposes class_desired as an acknowledgement of the request,
		// not as proof that the player class has been applied.  The previous
		// normal path advanced with m_iEmpClass=5 and class_desired=1, then
		// selected a spawn before the server had an applied infantry class.
		const bool classAccepted = currentClass == m_normalStart.cls;
		if (classAccepted && m_normalStart.classFrames >= 2)
		{
			m_normalStart.classStartComplete = true;
			m_normalStart.classCommandPending = false;
			int appliedSidearm = -1;
			int appliedPrimary = -1;
			int appliedGrenade = -1;
			int appliedEquipment = -1;
			bool sidearmDesired = false;
			bool primaryDesired = false;
			bool grenadeDesired = false;
			bool equipmentDesired = false;
			const bool sidearmKnown = readEmpiresIntProperty(
				m_pEdict, "m_iSidearmWeapon", appliedSidearm);
			const bool primaryKnown = readEmpiresIntProperty(
				m_pEdict, "m_iPrimaryWeapon", appliedPrimary);
			const bool grenadeKnown = readEmpiresIntProperty(
				m_pEdict, "m_iGrenade", appliedGrenade);
			const bool equipmentKnown = readEmpiresIntProperty(
				m_pEdict, "m_iEquipment", appliedEquipment);
			const bool sidearmDesiredKnown = readEmpiresBoolProperty(
				m_pEdict, "m_bSidearmWeaponDesired", sidearmDesired);
			const bool primaryDesiredKnown = readEmpiresBoolProperty(
				m_pEdict, "m_bPrimaryWeaponDesired", primaryDesired);
			const bool grenadeDesiredKnown = readEmpiresBoolProperty(
				m_pEdict, "m_bGrenadeDesired", grenadeDesired);
			const bool equipmentDesiredKnown = readEmpiresBoolProperty(
				m_pEdict, "m_bEquipmentDesired", equipmentDesired);
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=class-confirmed index=%d team=%d requested_class=%d class_after=%d class_property=%s class_desired_known=%d class_desired=%d frames=%d dead=%d",
				engine->IndexOfEdict(m_pEdict), currentTeam, m_normalStart.cls, currentClass,
				classPropertyName != nullptr ? classPropertyName : "unavailable",
				classDesiredKnown ? 1 : 0, classDesired ? 1 : 0,
				m_normalStart.classFrames, m_pPlayerInfo->IsDead() ? 1 : 0);
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=class-loadout-readback index=%d class=%d class_desired=%d sidearm=%d/%d sidearm_desired=%d/%d primary=%d/%d primary_desired=%d/%d grenade=%d/%d grenade_desired=%d/%d equipment=%d/%d equipment_desired=%d/%d",
				engine->IndexOfEdict(m_pEdict), currentClass, classDesired ? 1 : 0,
				appliedSidearm, sidearmKnown ? 1 : 0, sidearmDesired ? 1 : 0,
				sidearmDesiredKnown ? 1 : 0, appliedPrimary, primaryKnown ? 1 : 0,
				primaryDesired ? 1 : 0, primaryDesiredKnown ? 1 : 0,
				appliedGrenade, grenadeKnown ? 1 : 0, grenadeDesired ? 1 : 0,
				grenadeDesiredKnown ? 1 : 0, appliedEquipment, equipmentKnown ? 1 : 0,
				equipmentDesired ? 1 : 0, equipmentDesiredKnown ? 1 : 0);
			// Do not enter generic bot thinking yet. Spawn is a separate, not-yet-
			// implemented Empires lifecycle stage.
			return false;
		}

		if (engine->Time() >= m_normalStart.classDeadline)
		{
			m_normalStart.classCommandPending = false;
			m_normalStart.classStartFailed = true;
			logger->Log(LogLevel::ERROR,
				"Empires normal bot lifecycle=class-failed index=%d team=%d requested_class=%d class_after=%d class_property=%s class_desired_known=%d class_desired=%d frames=%d dead=%d",
				engine->IndexOfEdict(m_pEdict), currentTeam, m_normalStart.cls, currentClass,
				classPropertyName != nullptr ? classPropertyName : "unavailable",
				classDesiredKnown ? 1 : 0, classDesired ? 1 : 0,
				m_normalStart.classFrames, m_pPlayerInfo->IsDead() ? 1 : 0);
		}
		return false;
	}

	if (currentClass == requestedClass)
	{
		m_normalStart.classStartComplete = true;
		logger->Log(LogLevel::INFO,
			"Empires normal bot lifecycle=class-confirmed index=%d team=%d requested_class=%d class_after=%d class_property=%s class_desired_known=%d class_desired=%d frames=0 dead=%d",
			engine->IndexOfEdict(m_pEdict), currentTeam, requestedClass, currentClass,
			classPropertyName != nullptr ? classPropertyName : "unavailable",
			classDesiredKnown ? 1 : 0, classDesired ? 1 : 0,
			m_pPlayerInfo->IsDead() ? 1 : 0);
		return false;
	}

	char command[32];
	snprintf(command, sizeof(command), "changeclass %d\n", requestedClass);
	logger->Log(LogLevel::INFO,
		"Empires normal bot lifecycle=class-requested index=%d team=%d requested_class=%d class_before=%d class_property=%s class_desired_known=%d class_desired=%d command=%s dead=%d",
		engine->IndexOfEdict(m_pEdict), currentTeam, requestedClass, currentClass,
		classPropertyName != nullptr ? classPropertyName : "unavailable",
		classDesiredKnown ? 1 : 0, classDesired ? 1 : 0, command,
		m_pPlayerInfo->IsDead() ? 1 : 0);

	// This is the current public Empires command route verified against the
	// server's ValidateLoadout(true) path.  A desired class alone is not
	// sufficient: the four loadout commands must follow changeclass, with
	// changeequipment as the final validation/commit trigger.
	helpers->ClientCommand(m_pEdict, command);
	int loadoutSeed = engine != nullptr ? (std::max)(0, engine->IndexOfEdict(m_pEdict) - 1) : 0;
	int lawlietVariant = -1;
	if (EmpiresLawlietForceGrenadeLoadout(currentTeam, requestedClass, lawlietVariant))
		loadoutSeed = lawlietVariant;
	const EmpiresLoadoutSpec* loadout =
		findEmpiresNormalLoadout(currentTeam, requestedClass, loadoutSeed);
	if (loadout != nullptr && !m_normalStart.loadoutRequested)
	{
		char loadoutCommand[32];
		snprintf(loadoutCommand, sizeof(loadoutCommand),
			"changesidearm %d\n", loadout->sidearm);
		helpers->ClientCommand(m_pEdict, loadoutCommand);
		snprintf(loadoutCommand, sizeof(loadoutCommand),
			"changeprimary %d\n", loadout->primary);
		helpers->ClientCommand(m_pEdict, loadoutCommand);
		snprintf(loadoutCommand, sizeof(loadoutCommand),
			"changegrenade %d\n", loadout->grenade);
		helpers->ClientCommand(m_pEdict, loadoutCommand);
		snprintf(loadoutCommand, sizeof(loadoutCommand),
			"changeequipment %d\n", loadout->equipment);
		helpers->ClientCommand(m_pEdict, loadoutCommand);
		m_normalStart.loadoutRequested = true;
		if (requestedClass == EMP_CLASS_RIFLEMAN)
		{
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=rifleman-loadout-requested index=%d team=%d tuple=%d/%d/%d/%d",
				engine->IndexOfEdict(m_pEdict), currentTeam,
				loadout->sidearm, loadout->primary, loadout->grenade,
				loadout->equipment);
		}
		else
		{
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=class-loadout-requested index=%d team=%d class=%d tuple=%d/%d/%d/%d",
				engine->IndexOfEdict(m_pEdict), currentTeam, requestedClass,
				loadout->sidearm, loadout->primary, loadout->grenade,
				loadout->equipment);
		}
	}
	m_normalStart.classCommandPending = true;
	m_normalStart.cls = requestedClass;
	m_normalStart.classFrames = 0;
	m_normalStart.classDeadline = engine->Time() + 3.0f;
	return false;
}

void CBotEmpires::freeMapMemory()
{
	// Entity indices are per map.
	m_classSwitch.pending = false;
	m_classSwitch.respawn = false;
	m_classSwitch.pendingClass = -1;
	m_navGoal.active = false;
	m_navGoal.holdUntil = 0.0f;
	m_navGoal.nextPick = 0.0f;
	m_navGoal.resumeEntity = -1;
	m_navGoal.resumeType = -1;
	m_navGoal.resumeUntil = 0.0f;
	m_normalStart.initialRolloutStaggered = false;
	m_normalStart.deadSpawnValidateNext = 0.0f;
	m_sniper.lastWeaponIndex = -1;
	m_sniper.zoomResetNextTap = 0.0f;
	m_commanderCam.focusValid = false;
	m_commanderCam.focusUntil = 0.0f;
	m_commanderCam.lastTick = 0.0f;
	m_commanderCam.posValid = false;
	m_commanderCam.applyPostMove = false;
	m_commanderCam.diagLogged = false;
	m_navGoal.quickDrops = 0;
	m_voidWatch.nextCheck = 0.0f;
	m_voidWatch.since = -1.0f;
	m_voidWatch.killed = false;
	for (EmpiresNavGoalAvoid& slot : m_navGoal.avoid)
		slot = EmpiresNavGoalAvoid();
	EmpiresLocalYielding::Reset();
	endEmpiresRecoveryEpisode("MAP_LIFECYCLE");
	g_empireSquadRuntimeShadow.Reset();
	g_empireSquadMoveRecipient.Reset();
	g_empireSquadMoveIdentityTracker = RCBotSquadOrder::SquadIdentityTracker();
	m_heal.patientHeld = false;
	m_humanHealWait.reset();
	m_seekMedic.userId = -1;
	m_seekMedic.nearSince = 0.0f;
	if (isEmpiresScoutBinocularActionActive())
		failEmpiresScoutBinocularAction("map-shutdown-before-action-complete");
	clearEmpiresSquadGoals();
	resetEmpiresSkirmishState(true);
	const int previousIndex = m_pEdict != nullptr && engine != nullptr ? engine->IndexOfEdict(m_pEdict) : -1;
	if (previousIndex > 0)
		EmpiresLawlietOnBotReset(previousIndex);
	CBot::freeMapMemory();
	for (int i = 0; i < RCBOT_MAXPLAYERS; ++i)
	{
		m_playerObs.state[i] =
			static_cast<int>(EmpiresPlayerObservation::UNKNOWN);
		m_playerObs.edict[i] = nullptr;
		m_playerObs.userId[i] = -1;
	}
	m_normalStart.deathEventPending = false;
	m_footCombat.approachTarget = nullptr;
	m_footCombat.approachTaskIssued = false;
	m_footCombat.lastEnemyObscured = false;
	m_footCombat.lastEnemySearchActive = false;
	m_footCombat.lastEnemySearchTaskLogged = false;
	m_squad.observed = -1;
	m_squad.positionObserved = -1;
	m_squad.leaderObserved = false;
	m_squad.leaderKnownObserved = false;
	m_squad.nextActionTime = 0.0f;
	m_squad.joinAttempts = 0;
	resetEmpiresSquadGoalState();
	m_footCombat.engaged = false;
	m_engSupport.taskIssued = false;
	m_engSupport.nearby = false;
	m_engSupport.resupplyTaskIssued = false;
	m_engSupport.buildingIndex = -1;
	m_engSupport.waypoint = -1;
	m_engSupport.rejectedBuildingIndex = -1;
	m_engSupport.rejectedWaypoint = -1;
	m_engSupport.resupplyWaypoint = -1;
	m_engSupport.waypointOrigin = vec3_origin;
	m_engSupport.resupplyWaypointOrigin = vec3_origin;
	m_engSupport.nextTime = 0.0f;
	m_engSupport.unbuiltAssistNext = 0.0f;
	m_engSupport.rejectedUntil = 0.0f;
	m_engSupport.nextResupplyTime = 0.0f;
	m_hurtCover.meshCoverUntil = 0;
	m_hurtCover.coverScheduleActive = false;
	m_capture.approachIssued = false;
	m_capture.holdIssued = false;
	m_capture.approachPoint = -1;
	m_capture.routeWaypoint = -1;
	m_capture.approachRetries = 0;
	m_capture.interruptionLatch.reset();
	clearEmpiresStartAnchorRecovery();
	m_capture.routeIssuedTime = -1.0f;
	m_capture.rejectedPoint = -1;
	m_capture.approachOrigin = vec3_origin;
	m_capture.approachStartOrigin = vec3_origin;
	m_capture.nextApproachTime = 0.0f;
	m_capture.nextApproachProgressLogTime = 0.0f;
	m_capture.holdDeadline = 0.0f;
	m_capture.rejectedUntil = 0.0f;
	m_mine.nextLastKnownTime = 0.0f;
	m_mortar.nextVisibleTime = 0.0f;
	m_mortar.state = EmpiresMortarActionState::IDLE;
	m_mortar.team = -1;
	m_mortar.expectedIndex = -1;
	m_mortar.expectedUserId = -1;
	m_mortar.expectedEdict = nullptr;
	m_mortar.weapon = nullptr;
	m_mortar.shellBaseline = 0;
	m_mortar.shellIndex = -1;
	m_mortar.ammoBefore = -1;
	m_mortar.ammoAfter = -1;
	m_mortar.frames = 0;
	m_mortar.postureLogged = false;
	m_mortar.attackLogged = false;
	m_mortar.releaseLogged = false;
	m_mortar.deadline = 0.0f;
	m_mortar.shellDeadline = 0.0f;
	m_mine.state = EmpiresMineActionState::IDLE;
	m_mine.team = -1;
	m_mine.expectedIndex = -1;
	m_mine.expectedUserId = -1;
	m_mine.expectedEdict = nullptr;
	m_mine.weapon = nullptr;
	m_mine.projectileBaseline = 0;
	m_mine.projectileIndex = -1;
	m_mine.ammoBefore = -1;
	m_mine.ammoAfter = -1;
	m_mine.frames = 0;
	m_mine.deployObservations = 0;
	m_mine.settledFrames = 0;
	m_mine.triggerTargetUserId = -1;
	m_mine.triggerTargetIndex = -1;
	m_mine.triggerTargetHealthBefore = -1;
	m_mine.triggerTargetHealthAfter = -1;
	m_mine.triggerTargetEdict = nullptr;
	m_mine.triggerMode = false;
	m_mine.triggerDelaySeconds = 0.0f;
	m_mine.triggerPositionLogged = false;
	m_mine.triggerHoldLogged = false;
	m_mine.triggerImpactLogged = false;
	m_mine.triggerNaturalDeathLogged = false;
	m_mine.attackLogged = false;
	m_mine.releaseLogged = false;
	m_mine.deployLogged = false;
	m_mine.activationLast = -1;
	m_mine.activationUnavailableLogged = false;
	m_mine.activationLogged = false;
	m_mine.deployedTime = 0.0f;
	m_mine.deadline = 0.0f;
	m_mine.projectileDeadline = 0.0f;
	m_engRepairAction.state = EmpiresEngineerRepairActionState::IDLE;
	m_engRepairAction.team = -1;
	m_engRepairAction.expectedIndex = -1;
	m_engRepairAction.expectedUserId = -1;
	m_engRepairAction.expectedEdict = nullptr;
	m_engRepairAction.building = nullptr;
	m_engRepairAction.buildingIndex = -1;
	m_engRepairAction.healthBefore = -1;
	m_engRepairAction.healthLast = -1;
	m_engRepairAction.maxHealth = -1;
	m_engRepairAction.frames = 0;
	m_engRepairAction.deadline = 0.0f;
	m_engRepairAction.requireFullHealth = false;
	m_engRepairAction.progressLogged = false;
	m_engRepairAction.resetContactTracking(0.0f);
	m_engBuildAction.state = EmpiresEngineerBuildActionState::IDLE;
	m_engBuildAction.team = -1;
	m_engBuildAction.item = 1;
	m_engBuildAction.expectedIndex = -1;
	m_engBuildAction.expectedUserId = -1;
	m_engBuildAction.expectedEdict = nullptr;
	m_engBuildAction.targetWaypoint = -1;
	m_engBuildAction.baselineTurrets = 0;
	m_engBuildAction.baselineMaxIndex = -1;
	m_engBuildAction.resultIndex = -1;
	m_engBuildAction.frames = 0;
	m_engBuildAction.commandRequested = false;
	m_engBuildAction.completionCommandRequested = false;
	m_engBuildAction.attackSubmitted = false;
	m_engBuildAction.baselineLogged = false;
	m_engBuildAction.selectionLogged = false;
	m_engBuildAction.resultObservedLogged = false;
	m_engBuildAction.requireFullHealth = false;
	m_engBuildAction.target = vec3_origin;
	m_engBuildAction.deadline = 0.0f;
	m_engResupplyAction.state =
		EmpiresEngineerResupplyActionState::IDLE;
	m_engResupplyAction.team = -1;
	m_engResupplyAction.expectedIndex = -1;
	m_engResupplyAction.expectedUserId = -1;
	m_engResupplyAction.expectedEdict = nullptr;
	m_engResupplyAction.source = nullptr;
	m_engResupplyAction.sourceIndex = -1;
	m_engResupplyAction.sourceOrigin = vec3_origin;
	m_engResupplyAction.ammoType = -1;
	m_engResupplyAction.ammoBefore = -1;
	m_engResupplyAction.ammoLast = -1;
	m_engResupplyAction.clipBefore = -1;
	m_engResupplyAction.clipLast = -1;
	m_engResupplyAction.frames = 0;
		m_engResupplyAction.useSubmitted = false;
		m_engResupplyAction.useInputLogged = false;
		m_engResupplyAction.usePreRunLogged = false;
		m_engResupplyAction.useProcessedLogged = false;
	m_engResupplyAction.useTraceBlockedLogged = false;
	m_engResupplyAction.baselineLogged = false;
	m_engResupplyAction.depletionAttackSubmitted = false;
	m_engResupplyAction.depletionReadinessLogged = false;
	m_engResupplyAction.depletionReloadSubmitted = false;
	m_engResupplyAction.depletionComplete = false;
	m_engResupplyAction.depletionOnly = false;
	m_engResupplyAction.deadline = 0.0f;
	m_mortar.aimRequested = false;
	m_mortar.aimTargetWaypoint = -1;
	m_mortar.aimTarget = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimAngles = QAngle(0.0f, 0.0f, 0.0f);
	m_mortar.aimLaunchOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimComputed = false;
	m_mortar.aimViewApplied = false;
	m_mortar.aimTrajectorySamples = 0;
	m_mortar.aimLastSampleTime = 0.0f;
	m_mortar.aimFirstShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimLastShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	// Orders and timers of the old map: entity indices and gpGlobals->curtime
	// deadlines mean nothing on the next map. Initial values as in the header.
	m_vehicle = EmpiresVehicleBrain();
	m_killSpawn.nextCheck = 0.0f;
	m_killSpawn.last = -1.0e9f;
	m_killSpawn.nextBlockLog = 0.0f;
	m_killSpawn.id = -1;
	m_killSpawn.idUntil = 0.0f;
	m_killSpawn.missed = false;
	m_commanderEntry.stage = 0;
	m_commanderEntry.userId = -1;
	m_commanderEntry.vehicle = nullptr;
	m_commanderEntry.deadline = 0.0f;
	m_commanderEntry.spot = Vector(0.0f, 0.0f, 0.0f);
	m_commanderEntry.nextReplan = 0.0f;
	m_commanderBuild.stage = 0;
	m_commanderBuild.target = nullptr;
	m_commanderBuild.deadline = 0.0f;
	m_commanderBuild.driveGoal = Vector(0.0f, 0.0f, 0.0f);
	m_commanderBuild.buildTurret = false;
	m_commanderBuild.turretStarted = false;
	m_commanderBuild.hunt = false;
	m_commanderBuild.siteDrive = false;
	m_commanderBuild.huntZone = 0.0f;
	m_commanderEconomy = CommanderEconomyState();
	m_guardOrder.nextCheck = 0.0f;
	m_guardOrder.loggedTarget = -1;
	m_buildAssign.stage = 0;
	m_buildAssign.attempts = 0;
	m_buildAssign.building = nullptr;
	m_buildAssign.start = 0.0f;
	m_buildAssign.nextTry = 0.0f;
	m_buildAssign.spot = Vector(0.0f, 0.0f, 0.0f);
	m_buildAssign.nextLog = 0.0f;
	m_buildAssign.kitAim = Vector(0.0f, 0.0f, 0.0f);
	m_buildAssign.resetSectorState();
	m_buildAssign.mapBrushScanAt = 0.0f;
	m_buildAssign.mapBrushCooldowns.Clear();
	m_revive.target = 0;
	m_revive.retries.clear();
	m_revive.until = 0.0f;
	m_revive.nextNav = 0.0f;
	m_revive.sent = 0.0f;
	m_revive.kitWork = false;
	m_revive.nextSearch = 0.0f;
	m_revive.nextLog = 0.0f;
	m_revive.deathTime = 0.0f;
	m_revive.holdLogged = false;
	m_revive.holdActive = false;
	m_turretBuild.refinery = 0;
	m_turretBuild.attempt = 0;
	m_turretBuild.building = 0;
	m_turretBuild.buildItem = 1;
	m_turretBuild.assignRejects = 0;
	m_turretBuild.armed = false;
	m_turretHandoff = EmpiresTurretBuildHandoff();
	m_ammoCrate.stage = 0;
	m_ammoCrate.vehicle = -1;
	m_ammoCrate.receiverUserId = -1;
	m_ammoCrate.tries = 0;
	m_ammoCrate.nextSearch = 0.0f;
	m_heal.target = 0;
	m_heal.targetUserId = -1;
	m_heal.skipUserId = -1;
	m_useBuild.target = 0;
	m_heal.nextSearch = 0.0f;
	m_heal.attacking = false;
	m_wreckClear.target = 0;
	m_wreckClear.lastHp = -1;
	m_wreckClear.bay = false;
	m_wreckClear.attacking = false;
	m_wreckClear.progressLogged = false;
	m_wreckClear.nextSearch = 0.0f;
	m_wreckClear.nextNav = 0.0f;
	m_wreckClear.progressAt = 0.0f;
	m_wreckClear.bestDist = 1.0e9f;
	m_wreckClear.bayEnemyNextNav = 0.0f;
	m_turretBuild.spot = vec3_origin;
	m_turretBuild.yaw = 0.0f;
	m_turretBuild.until = 0.0f;
	m_turretBuild.nextNav = 0.0f;
	m_turretBuild.nextSearch = 0.0f;
	m_turretBuild.nextLog = 0.0f;
	m_footCombat.lastSpotTarget = nullptr;
	m_footCombat.nextSpotTime = 0.0f;
	m_navGoal.type = -1;
	m_navGoal.entity = -1;
	m_navGoal.origin = Vector(0, 0, 0);
	m_navGoal.start = 0.0f;
	m_navGoal.deadline = 0.0f;
	m_navGoal.arrivedAtCapture = false;
	m_navGoal.retries = 0;
	m_navGoal.attempts = 0;
	m_navGoal.defendHoldEntity = -1;
	m_navGoal.defendHoldOrigin = vec3_origin;
	m_navGoal.defendMineNext = 0.0f;
	m_navGoal.defendMineAimUntil = 0.0f;
	m_navGoal.defendMineFullLogged = false;
	m_navGoal.resumeEntity = -1;
	m_navGoal.resumeType = -1;
	m_navGoal.resumeUntil = 0.0f;
	m_hurtCover.lastHealth = 0;
	m_turretThreat.entity = 0;
	m_turretThreat.origin = vec3_origin;
	m_turretThreat.range = 0.0f;
	m_turretThreat.level = 1;
	m_turretThreat.until = 0.0f;
	m_turretThreat.retreatPending = false;
	m_turretThreat.retreating = false;
	m_turretThreat.retreatIsLosCover = false;
	m_turretThreat.retreatPoint = vec3_origin;
	m_turretThreat.retreatDeadline = 0.0f;
	m_turretThreat.proactiveCheckAt = 0.0f;
	m_turretThreat.proactiveCooldownUntil = 0.0f;
	m_turretThreat.hitBy = nullptr;
	m_turretThreat.fireTarget = nullptr;
	m_turretAttack.rocketTarget = nullptr;
	m_turretAttack.rocketWeapon = nullptr;
	m_turretAttack.rocketAim = QAngle(0.0f, 0.0f, 0.0f);
	m_turretAttack.rocketUntil = 0.0f;
	m_turretAttack.rocketAmmoType = -1;
	m_turretAttack.rocketAmmo = 0;
	m_turretAttack.rocketHealth = 0;
	m_turretAttack.rocketFired = false;
	m_turretAttack.rocketApproach = false;
	m_turretAttack.rocketIsThreat = false;
	m_rpg = EmpiresRpgState();
	m_buildingAttack.next = 0.0f;
	m_buildingAttack.target = nullptr;
	m_buildingAttack.mode = 0;
	m_buildingAttack.until = 0.0f;
	m_buildingAttack.readyAt = 0.0f;
	m_buildingAttack.pressUntil = 0.0f;
	m_seismic.active = false;
	m_seismic.running = false;
	m_seismic.holdUntil = 0.0f;
	m_seismic.burstTarget = 0;
	m_seismic.burstThrows = 0;
	m_seismic.skipUntil = 0.0f;
	m_seismic.trackProjectile = 0;
	m_seismic.trackStart = 0.0f;
	m_seismic.trackResultAt = 0.0f;
	m_buildingAttack.thrown = false;
	if (m_doorButton.button >= 0 && engine != nullptr && m_pEdict != nullptr)
		EmpiresReleaseDoorButtonClaim(engine->GetPlayerUserId(m_pEdict));
	m_doorButton.button = -1;
	m_doorButton.door = -1;
	m_doorButton.origin = Vector(0, 0, 0);
	m_doorButton.until = 0.0f;
	m_doorButton.next = 0.0f;
	m_doorButton.lastUse = 0.0f;
	m_doorButton.moving = false;
	m_turretAttack.mortarNext = 0.0f;
	m_turretAttack.fireMoveUntil = 0.0f;
	m_turretAttack.fireMoveNext = 0.0f;
	m_turretAttack.mortarFails = 0;
	m_turretAttack.mortarShots = 0;
	m_turretAttack.lastFireSpot = vec3_origin;
	m_turretAttack.failedMortarSpot = vec3_origin;
	m_turretAttack.settleOrigin = vec3_origin;
	m_turretAttack.settledSince = 0.0f;
	m_turretAttack.mortarWasActive = false;
	m_turretAttack.outOfReachLogged = false;
	resetNormalStartState();
}

// A standing commander order keeps an engineer from a vehicle's repair or ammo call, except near
// the order: guard and attack location stay set for the whole round (RE commander-order-types),
// so a guard on the repair station blocked every call right there (expert review 15.11.).
int CBotEmpires::readEmpiresGuardTargetIndex() const
{
	if (m_guardOrder.testTarget > 0)
		return m_guardOrder.testTarget;
	int order = 0;
	if (m_pEdict == nullptr || m_pEdict->IsFree() ||
		!readEmpiresIntProperty(m_pEdict, "m_iCommandType", order) || order != 4)
		return -1;
	return ReadEmpiresCommandTargetIndex(m_pEdict);
}

bool CBotEmpires::commanderOrderHoldsFrom(edict_t* vehicle)
{
	if (vehicle == nullptr || m_pEdict == nullptr || engine == nullptr || gpGlobals == nullptr)
		return false;
	if (m_guardOrder.testTarget > 0 && m_guardOrder.testTarget == engine->IndexOfEdict(vehicle))
		return false;
	int order = 0;
	if (!readEmpiresIntProperty(m_pEdict, "m_iCommandType", order) || order == 0)
		return false;
	const Vector at = CBotGlobals::entityOrigin(vehicle);
	if (order == 4)
	{
		const int targetIndex = ReadEmpiresCommandTargetIndex(m_pEdict);
		if (targetIndex == engine->IndexOfEdict(vehicle))
			return false; // guards this very vehicle
		edict_t* target = targetIndex > 0 && targetIndex < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(targetIndex) : nullptr;
		if (target != nullptr && !target->IsFree() && (CBotGlobals::entityOrigin(target) - at).Length2D() < 800.0f)
			return false; // next to the guarded building
	}
	Vector spot;
	if ((order == 2 || order == 4) && readEmpiresEntityVectorProperty(m_pEdict, "m_vCommandLocation", spot) &&
		spot.LengthSqr() > 1.0f && (spot - at).Length2D() < 800.0f)
		return false;
	return true;
}

EmpiresPriority::GuardTargetKind CBotEmpires::classifyEmpiresGuardTarget(const int targetEnt) const
{
	if (targetEnt <= 0 || engine == nullptr || gpGlobals == nullptr || targetEnt >= gpGlobals->maxEntities)
		return EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
	edict_t* e = engine->PEntityOfEntIndex(targetEnt);
	if (e == nullptr || e->IsFree())
		return EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
	if (targetEnt <= gpGlobals->maxClients)
	{
		IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		if ((info != nullptr && info->IsInAVehicle()) || EmpiresVehiclePlayerVehicle(this, e) >= 0)
			return EmpiresPriority::GuardTargetKind::VEHICLE;
		return EmpiresPriority::GuardTargetKind::HUMAN_INFANTRY;
	}
	const char* cls = e->GetClassName();
	if (cls != nullptr && (std::strcmp(cls, "emp_vehicle") == 0 ||
		std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0))
		return EmpiresPriority::GuardTargetKind::VEHICLE;
	return EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
}

Vector CBotEmpires::computeEmpiresGuardFollowSpot(edict_t* targetEdict,
	const EmpiresPriority::GuardTargetKind kind) const
{
	if (targetEdict == nullptr || targetEdict->IsFree())
		return vec3_origin;
	const Vector targetOrigin = CBotGlobals::entityOrigin(targetEdict);
	if (kind == EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION || engine == nullptr)
		return targetOrigin;

	Vector fwd(1.0f, 0.0f, 0.0f), right(0.0f, 1.0f, 0.0f);
	const int targetIdx = engine->IndexOfEdict(targetEdict);
	QAngle ang(0.0f, 0.0f, 0.0f);
	if (targetIdx > 0 && gpGlobals != nullptr && targetIdx <= gpGlobals->maxClients)
	{
		IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(targetEdict) : nullptr;
		if (info != nullptr)
			ang = info->GetAbsAngles();
	}
	else if (targetEdict->GetCollideable() != nullptr)
	{
		ang = targetEdict->GetCollideable()->GetCollisionAngles();
	}
	ang.x = 0.0f;
	ang.z = 0.0f;
	AngleVectors(ang, &fwd, &right, nullptr);

	int position = 0;
	if (m_pEdict != nullptr)
		(void)readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position);
	const int slotIndex = position > 0 ? position :
		(m_pEdict != nullptr ? ((engine->GetPlayerUserId(m_pEdict) & 3) + 1) : 1);
	float backDist = 0.0f, sideDist = 0.0f;
	EmpiresPriority::ComputeGuardFollowOffset(kind, slotIndex, backDist, sideDist);
	Vector desiredSpot = targetOrigin - fwd * backDist + right * sideDist;
	if (RCBotNavMesh::IsLoaded())
	{
		Vector snapped;
		if (RCBotNavMesh::ClosestPointOnMesh(desiredSpot, 140.0f, snapped))
			desiredSpot = snapped;
		else if (RCBotNavMesh::ClosestPointOnMesh(targetOrigin, 180.0f, snapped))
			desiredSpot = snapped;
	}
	return desiredSpot;
}

bool CBotEmpires::getEmpiresFollowHumanSquadLeaderAnchor(Vector& outAnchor,
	EmpiresPriority::GuardTargetKind& outKind) const
{
	outAnchor = vec3_origin;
	outKind = EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
	if (!isFollowingHumanSquadLeader() || m_pEdict == nullptr || m_pPlayerInfo == nullptr || engine == nullptr)
		return false;
	const int team = m_pPlayerInfo->GetTeamIndex();
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;
	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	edict_t* leader = leaderUserId > 0 ? CBotGlobals::playerByUserId(leaderUserId) : nullptr;
	if (leader == nullptr || leader->IsFree())
		return false;
	outAnchor = CBotGlobals::entityOrigin(leader);
	outKind = classifyEmpiresGuardTarget(engine->IndexOfEdict(leader));
	return outAnchor.IsValid();
}

bool CBotEmpires::hasActiveHumanCommanderOrder(int* outType, int* outTargetEnt, Vector* outTarget,
	bool* outFromSquadLeader) const
{
	if (outType != nullptr)
		*outType = 0;
	if (outTargetEnt != nullptr)
		*outTargetEnt = 0;
	if (outTarget != nullptr)
		*outTarget = vec3_origin;
	if (outFromSquadLeader != nullptr)
		*outFromSquadLeader = false;
	if (!rcbot_empires_human_order_strict.GetBool() || m_pEdict == nullptr || m_pEdict->IsFree() ||
		engine == nullptr || gpGlobals == nullptr || m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsFakeClient())
		return false;

	int cmdType = 0;
	int targetEnt = 0;
	Vector targetPos = vec3_origin;
	if (m_guardOrder.testTarget > 0)
	{
		cmdType = EmpiresPriority::kOrderGuard;
		targetEnt = m_guardOrder.testTarget;
	}
	else if (!readEmpiresIntProperty(m_pEdict, "m_iCommandType", cmdType))
	{
		return false;
	}

	const int team = CClassInterface::getTeam(m_pEdict);
	const int client = engine->IndexOfEdict(m_pEdict);
	const bool fromSquadLeader = (m_guardOrder.testTarget <= 0) && EmpiresOrderIsFromSquadLeader(m_pEdict);
	const bool ownBotOrder = !fromSquadLeader && EmpiresCommanderOrderIsOurs(team, client);
	if (!EmpiresPriority::IsStrictHumanOrder(true, cmdType, ownBotOrder, false, fromSquadLeader))
		return false;

	if (cmdType == EmpiresPriority::kOrderAttackTarget || cmdType == EmpiresPriority::kOrderGuard)
	{
		if (targetEnt <= 0)
			targetEnt = ReadEmpiresCommandTargetIndex(m_pEdict);
		edict_t* e = targetEnt > 0 && targetEnt < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(targetEnt) : nullptr;
		if (e != nullptr && !e->IsFree() && e != m_pEdict)
		{
			// For Attack-Target, verify the target is still alive/standing.
			if (cmdType == EmpiresPriority::kOrderAttackTarget)
			{
				const char* cls = e->GetClassName();
				const bool isVeh = cls != nullptr && (std::strcmp(cls, "emp_vehicle") == 0 ||
					std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0);
				if (isVeh)
				{
					if (!EmpiresVehicleAlive(this, e))
						return false;
				}
				else if (targetEnt <= gpGlobals->maxClients)
				{
					if (!CBotGlobals::entityIsAlive(e) || EmpiresPlayerLifeStateDead(e))
						return false;
				}
				else
				{
					int hp = 0;
					if (!readEmpiresEntityIntProperty(e, "m_iHealth", hp) || hp <= 0)
						return false;
				}
			}
			targetPos = EmpiresBuildingWorldPos(e);
		}
		else if (cmdType == EmpiresPriority::kOrderGuard &&
			readEmpiresEntityVectorProperty(m_pEdict, "m_vCommandLocation", targetPos) &&
			targetPos.IsValid() && targetPos.LengthSqr() > 1.0f)
		{
			targetEnt = 0;
		}
		else
		{
			return false;
		}
	}
	else
	{
		if (!readEmpiresEntityVectorProperty(m_pEdict, "m_vCommandLocation", targetPos) || !targetPos.IsValid())
			return false;
	}

	if (outType != nullptr)
		*outType = cmdType;
	if (outTargetEnt != nullptr)
		*outTargetEnt = targetEnt;
	if (outTarget != nullptr)
		*outTarget = targetPos;
	if (outFromSquadLeader != nullptr)
		*outFromSquadLeader = fromSquadLeader;
	return true;
}

bool CBotEmpires::hasActiveEmpiresMoveAnchor() const
{
	return m_moveAnchor.active && gpGlobals != nullptr && gpGlobals->curtime < m_moveAnchor.until;
}

void CBotEmpires::clearEmpiresMoveAnchor(const char* reason)
{
	if (!m_moveAnchor.active)
		return;
	RCBOT_DIAG("[RCBOT2] commander-move anchor-end userid=%d reason=%s\n",
		engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
		reason != nullptr ? reason : "cleared");
	m_moveAnchor.active = false;
	m_moveAnchor.pos = vec3_origin;
	m_moveAnchor.until = 0.0f;
	m_moveAnchor.scanAt = 0.0f;
	m_commanderMove.shadow.ClearMoveAnchorHold();
}

bool CBotEmpires::handleEmpiresMoveAnchorHold()
{
	if (!m_moveAnchor.active || gpGlobals == nullptr || engine == nullptr || !isAlive())
		return false;
	const float now = gpGlobals->curtime;
	if (now >= m_moveAnchor.until || !rcbot_empires_human_order_strict.GetBool())
	{
		clearEmpiresMoveAnchor("expired");
		return false;
	}
	// If a new commander order arrived, it already cleared the anchor or takes over immediately.
	if (hasActiveHumanCommanderOrder())
	{
		clearEmpiresMoveAnchor("superseded");
		return false;
	}
	if (m_buildAssign.stage > 0 || isEmpiresEngineerRepairActionActive() ||
		empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return true;

	// Engineers build/repair any unfinished or damaged friendly structure right at the Move anchor.
	if (isEmpiresEngineerClass() && now >= m_moveAnchor.scanAt)
	{
		m_moveAnchor.scanAt = now + 1.5f;
		edict_t* bestBld = nullptr;
		float bestDist = EmpiresPriority::kMoveAnchorRadius + 1.0f;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cls = e->GetClassName();
			const bool isBld = std::strncmp(cls, "emp_building", 12) == 0 &&
				std::strstr(cls, "physbox") == nullptr && std::strstr(cls, "panel") == nullptr;
			const bool isMap = std::strcmp(cls, "emp_eng_map_brush") == 0 ||
				std::strcmp(cls, "emp_eng_map_model") == 0;
			const bool isWall = std::strcmp(cls, "emp_eng_walls") == 0;
			if (!isBld && !isMap && !isWall)
				continue;
			const int t = CClassInterface::getTeam(e);
			if (t != getTeam() && !(isMap && t == 0))
				continue;
			int hp = -1, mh = -1;
			if (!readEmpiresEntityIntProperty(e, "m_iHealth", hp) ||
				!readEmpiresEntityIntProperty(e, "m_iMaxHealth", mh) || mh <= 0 || hp >= mh ||
				(isMap && hp <= 0))
				continue;
			const float d = EmpiresBuildingDistance2D(e, m_moveAnchor.pos);
			if (d <= EmpiresPriority::kMoveAnchorRadius && d < bestDist)
			{
				bestDist = d;
				bestBld = e;
			}
		}
		if (bestBld != nullptr && requestEmpiresBuildAssignment(bestBld, EmpiresPriority::TIER_EMERGENCY))
		{
			RCBOT_DIAG("[RCBOT2] commander-move anchor-repair userid=%d building=%d class=%s dist=%.0f\n",
				engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(bestBld), bestBld->GetClassName(), bestDist);
			return true;
		}
	}

	// Local combat inside the Move anchor: skirmish visible enemy soldiers without leaving the anchor.
	if (m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && handleEmpiresSkirmish())
		return true;

	// Drift back if pushed outside the anchor radius.
	const float distToAnchor = (getOrigin() - m_moveAnchor.pos).Length2D();
	if (distToAnchor > EmpiresPriority::kMoveAnchorRadius && !hasActiveNavigationIntent() &&
		m_pSchedules != nullptr && m_pSchedules->isEmpty())
	{
		requestNavigation(m_moveAnchor.pos, RCBotNavigation::NavigationPolicy::AUTO, 0);
	}
	return true;
}

bool CBotEmpires::handleEmpiresGuardOrderHold()
{
	int orderType = 0;
	int targetEnt = 0;
	Vector anchor = vec3_origin;
	if (!hasActiveHumanCommanderOrder(&orderType, &targetEnt, &anchor) ||
		orderType != EmpiresPriority::kOrderGuard || !isAlive())
		return false;
	if (m_buildAssign.stage > 0 || isEmpiresEngineerRepairActionActive() ||
		empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return false;

	// Inside the target-typed guard leash: allow local skirmish (clamped to leash in handleEmpiresSkirmish)
	// and allow Engineers to repair/heal nearby inside the leash; never let TeamDirector pull the bot out.
	const EmpiresPriority::GuardTargetKind guardKind = classifyEmpiresGuardTarget(targetEnt);
	const EmpiresPriority::GuardLeashProfile guardProfile =
		EmpiresPriority::LeashProfileForGuardTarget(guardKind);
	const float distToAnchor = (getOrigin() - anchor).Length2D();
	const bool tooCloseToTarget = guardKind != EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION &&
		distToAnchor < guardProfile.personalSpaceMinDist;
	if (distToAnchor > guardProfile.followTriggerDist || tooCloseToTarget)
	{
		if (!hasActiveNavigationIntent() && m_pSchedules != nullptr && m_pSchedules->isEmpty())
		{
			edict_t* targetEdict = (targetEnt > 0 && engine != nullptr && gpGlobals != nullptr &&
				targetEnt < gpGlobals->maxEntities) ? engine->PEntityOfEntIndex(targetEnt) : nullptr;
			const Vector followSpot = (targetEdict != nullptr && !targetEdict->IsFree() &&
				guardKind != EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION)
				? computeEmpiresGuardFollowSpot(targetEdict, guardKind) : anchor;
			requestNavigation(followSpot, RCBotNavigation::NavigationPolicy::AUTO, 0);
		}
		return true;
	}
	if (m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && handleEmpiresSkirmish())
		return true;
	if (isEmpiresEngineerClass())
	{
		// Allow local vehicle/CV repair when guarding a vehicle/CV or damaged friend within leash.
		if (handleEmpiresVehicleRepairRequest())
			return true;
	}
	return true;
}
